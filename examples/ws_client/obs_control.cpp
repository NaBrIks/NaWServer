// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Oleg Kozhevnikov

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <bcrypt.h>
#include <wincrypt.h>
#include <NaWServer/backends/windows_tcp.h>
#include <NaWServer/json.h>
#include <NaWServer/ws_client.h>
#include <array>
#include <charconv>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <string_view>

namespace
{
	using namespace NaWServer;
	constexpr std::uint32_t reply_timeout_ms = 5000;

	bool fail(const char *message)
	{
		std::fprintf(stderr, "%s\n", message);
		return false;
	}

	bool hashBase64(std::string &input, std::string &output)
	{
		BCRYPT_ALG_HANDLE algorithm = nullptr;
		const auto opened = BCryptOpenAlgorithmProvider(&algorithm, BCRYPT_SHA256_ALGORITHM, nullptr, 0);
		if(opened < 0)
			return false;

		std::array<unsigned char, 32> digest{};
		const auto hashed = BCryptHash(algorithm, nullptr, 0,
		        reinterpret_cast<unsigned char *>(input.data()), static_cast<ULONG>(input.size()),
		        digest.data(), static_cast<ULONG>(digest.size()));
		BCryptCloseAlgorithmProvider(algorithm, 0);
		SecureZeroMemory(input.data(), input.size());
		if(hashed < 0)
			return false;

		std::array<char, 64> encoded{};
		DWORD size = static_cast<DWORD>(encoded.size());
		if(!CryptBinaryToStringA(digest.data(), static_cast<DWORD>(digest.size()),
		    CRYPT_STRING_BASE64 | CRYPT_STRING_NOCRLF, encoded.data(), &size))
			return false;

		output.assign(encoded.data());
		return true;
	}

	bool environmentPassword(std::string &password)
	{
		const auto *value = _wgetenv(L"OBS_WS_PASSWORD");
		if(!value)
			return false;

		const auto bytes = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, value, -1, nullptr, 0, nullptr, nullptr);
		if(bytes < 2 || bytes > 1025)
			return false;

		password.resize(static_cast<std::size_t>(bytes));
		if(!WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, value, -1,
		    password.data(), bytes, nullptr, nullptr))
			return false;

		password.resize(static_cast<std::size_t>(bytes - 1));
		return true;
	}

	// Authentication belongs to this OBS application example. WSClient itself
	// transports arbitrary text/binary messages and has no JSON or OBS dependency.
	class ObsSession
	{
		WSClient &client_;
		alignas(std::max_align_t) std::array<std::uint8_t, 8192> json_storage_{};
		json::Document document_{json_storage_.data(), json_storage_.size(),
			                     json::Limits{32768, 4096, 256, 8, 1024}};
		std::array<char, 1024> outgoing_{};
		std::uint64_t request_id_ = 0;

		bool receive(std::uint64_t expected_opcode)
		{
			const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(reply_timeout_ms);
			while(std::chrono::steady_clock::now() < deadline)
			{
				const auto remaining = std::chrono::duration_cast<std::chrono::milliseconds>(
					deadline - std::chrono::steady_clock::now()).count();
				const auto event = client_.receive(static_cast<std::uint32_t>(remaining > 0 ? remaining : 0));
				if(event.type == WSClientEventType::Idle || event.type == WSClientEventType::Pong)
					continue;

				if(event.type != WSClientEventType::Text)
					return fail("OBS closed the connection or returned a non-text message");

				const std::string_view text(reinterpret_cast<const char *>(event.payload.data()), event.payload.size());
				if(document_.parse(text) != json::Error::None)
					return fail("OBS JSON exceeded this example's limits or was invalid");

				std::uint64_t opcode = 0;
				if(!document_.unsignedInteger(document_.member(document_.root(), "op"), opcode))
					return fail("OBS reply has no valid opcode");

				// Event subscriptions are disabled, but already queued events may
				// still be delivered. The same absolute deadline covers them.
				if(opcode == 5)
					continue;

				return opcode == expected_opcode || fail("Unexpected OBS opcode");
			}
			return fail("OBS reply deadline expired");
		}

		json::Value data() const
		{
			return document_.member(document_.root(), "d");
		}

		bool decode(json::Value value, std::string &decoded) const
		{
			std::array<char, 512> bytes{};
			std::size_t size = 0;
			if(!document_.decode(value, bytes.data(), bytes.size(), size))
				return false;

			decoded.assign(bytes.data(), size);
			return true;
		}

		bool number(json::Value value, double &decoded) const
		{
			if(document_.real(value, decoded))
				return true;

			std::int64_t integer = 0;
			if(!document_.signedInteger(value, integer))
				return false;

			decoded = static_cast<double>(integer);
			return true;
		}

		bool send(json::Writer &writer)
		{
			if(!writer.finish(json_storage_.data(), json_storage_.size(),
			    json::Limits{1024, 512, 32, 8, 64}))
				return fail("OBS request exceeds the example's output limit");

			const auto sent = client_.sendText(writer.view());
			if(sent.error != WSClientError::None)
				return fail("Could not send OBS request");

			return true;
		}

		bool request(std::string_view type, const char *request_data = nullptr)
		{
			++request_id_;
			std::array<char, 32> identifier{};
			const auto converted = std::to_chars(identifier.data(), identifier.data() + identifier.size(), request_id_);
			if(converted.ec != std::errc{})
				return fail("Request identifier overflow");

			const std::string_view identifier_view(identifier.data(),
			    static_cast<std::size_t>(converted.ptr - identifier.data()));
			json::Writer writer(outgoing_.data(), outgoing_.size());
			writer.append("{\"op\":6,\"d\":{\"requestType\":");
			writer.string(type);
			writer.append(",\"requestId\":");
			writer.string(identifier_view);
			if(request_data)
			{
				writer.append(",\"requestData\":");
				writer.append(request_data);
			}

			writer.append("}}");
			if(!send(writer) || !receive(7))
				return false;

			const auto response = data();
			if(!document_.equals(document_.member(response, "requestId"), identifier_view) ||
			    !document_.equals(document_.member(response, "requestType"), type))
				return fail("OBS response did not match its request");

			const auto status = document_.member(response, "requestStatus");
			bool success = false;
			if(!document_.boolean(document_.member(status, "result"), success) || !success)
			{
				std::uint64_t code = 0;
				(void)document_.unsignedInteger(document_.member(status, "code"), code);
				std::fprintf(stderr, "OBS request failed, code=%llu\n", static_cast<unsigned long long>(code));
				return false;
			}

			return true;
		}

	public:
		explicit ObsSession(WSClient &client)
		  : client_(client)
		{
		}

		bool identify()
		{
			if(!receive(0))
				return false;

			const auto hello = data();
			std::uint64_t rpc_version = 0;
			if(!document_.unsignedInteger(document_.member(hello, "rpcVersion"), rpc_version) || rpc_version < 1)
				return fail("OBS does not support RPC version 1");

			const auto authentication = document_.member(hello, "authentication");
			std::string response;
			if(authentication)
			{
				std::string password;
				if(!environmentPassword(password))
					return fail("OBS requires authentication. Set OBS_WS_PASSWORD (maximum 1024 bytes)");

				std::string salt, challenge;
				if(!decode(document_.member(authentication, "salt"), salt) ||
				    !decode(document_.member(authentication, "challenge"), challenge))
					return fail("OBS authentication challenge exceeded the example's limits");

				std::string input = password + salt;
				SecureZeroMemory(password.data(), password.size());
				std::string secret;
				if(!hashBase64(input, secret))
					return fail("Could not hash OBS authentication secret");

				input = secret + challenge;
				SecureZeroMemory(secret.data(), secret.size());
				if(!hashBase64(input, response))
					return fail("Could not hash OBS authentication response");
			}

			json::Writer writer(outgoing_.data(), outgoing_.size());
			writer.append("{\"op\":1,\"d\":{\"rpcVersion\":1,\"eventSubscriptions\":0");
			if(authentication)
			{
				writer.append(",\"authentication\":");
				writer.string(response);
			}

			writer.append("}}");
			if(!send(writer) || !receive(2))
				return false;

			std::uint64_t negotiated = 0;
			if(!document_.unsignedInteger(document_.member(data(), "negotiatedRpcVersion"),
			    negotiated) || negotiated != 1)
				return fail("Unexpected negotiated OBS RPC version");

			std::puts("OBS identified, RPC 1");
			return true;
		}

		bool inspect()
		{
			if(!request("GetVersion"))
				return false;

			const auto version = document_.member(data(), "responseData");
			std::string obs_version, websocket_version;
			if(!decode(document_.member(version, "obsVersion"), obs_version) ||
			    !decode(document_.member(version, "obsWebSocketVersion"), websocket_version))
				return fail("Invalid OBS version response");

			std::printf("OBS %s, obs-websocket %s\n", obs_version.c_str(), websocket_version.c_str());
			if(!request("GetStats"))
				return false;

			double fps = 0, cpu = 0;
			const auto stats = document_.member(data(), "responseData");
			if(!number(document_.member(stats, "activeFps"), fps) ||
			    !number(document_.member(stats, "cpuUsage"), cpu))
				return fail("Invalid OBS statistics response");

			std::printf("Rendering %.2f FPS, CPU %.2f%%\n", fps, cpu);
			return true;
		}

		bool verifyControl()
		{
			if(!request("GetStudioModeEnabled"))
				return false;

			bool before = false;
			const auto state = document_.member(data(), "responseData");
			if(!document_.boolean(document_.member(state, "studioModeEnabled"), before))
				return fail("Invalid OBS studio-mode response");

			if(!request("SetStudioModeEnabled", before ? "{\"studioModeEnabled\":true}" :
			    "{\"studioModeEnabled\":false}") || !request("GetStudioModeEnabled"))
				return false;

			bool after = false;
			if(!document_.boolean(document_.member(document_.member(data(), "responseData"), "studioModeEnabled"),
			    after) ||
			    after != before)
				return fail("OBS studio mode changed while verifying the same-value setter");

			std::printf("OBS accepted SetStudioModeEnabled, confirmed %s\n", after ? "enabled" : "disabled");
			return true;
		}

	};

	struct Arguments
	{
		const char *address = "127.0.0.1";
		std::uint16_t port = 4455;
		bool verify_control = false;
	};

	bool arguments(int count, char **values, Arguments &result)
	{
		for(int index = 1; index < count; ++index)
		{
			const std::string_view option(values[index]);
			if(option == "--verify-control")
				result.verify_control = true;
			else if(option == "--address" && index + 1 < count)
				result.address = values[++index];
			else if(option == "--port" && index + 1 < count)
			{
				const std::string_view text(values[++index]);
				unsigned port = 0;
				const auto parsed = std::from_chars(text.data(), text.data() + text.size(), port);
				if(parsed.ec != std::errc{} || parsed.ptr != text.data() + text.size() || port == 0 || port > 65535)
					return fail("Port must be in 1..65535");

				result.port = static_cast<std::uint16_t>(port);
			}
			else
				return fail("Usage: nawserver_obs_control [--address IPv4] [--port 4455] [--verify-control]");
		}
		return true;
	}

	bool run(tcp::WindowsTransport &transport, const Arguments &options)
	{
		std::array<std::uint8_t, 32768> message{};
		std::array<char, 2048> handshake{};
		std::array<std::uint8_t, 1024> transmit{};
		WSClientOptions client_options;
		client_options.message_limit = message.size();
		WSClient client(transport,
		    {message.data(), message.size(), handshake.data(), handshake.size(), transmit.data(), transmit.size()},
		    client_options);
		const auto connection = client.connect({options.address, options.port, options.address, "/",
		                                        "obswebsocket.json"});
		if(connection.error != WSClientError::None)
		{
			std::fprintf(stderr, "WSClient connection failed, error=%u\n", static_cast<unsigned>(connection.error));
			return false;
		}

		ObsSession session(client);
		const bool success = session.identify() && session.inspect() &&
		    (!options.verify_control || session.verifyControl());
		const auto closed = client.close();
		if(closed.error != WSClientError::None)
			client.abort();

		return success && closed.error == WSClientError::None;
	}

}

int main(int argc, char **argv)
{
	Arguments options;
	if(!arguments(argc, argv, options))
		return 1;

	tcp::WindowsTransport transport;
	if(transport.start().status != tcp::Status::Ok)
	{
		fail("Could not initialize Winsock");
		return 1;
	}

	const bool success = run(transport, options);
	const auto stopped = transport.stop();
	if(stopped.status != tcp::Status::Ok)
	{
		fail("Transport still owns a socket or Winsock cleanup failed");
		return 1;
	}

	return success ? 0 : 1;
}
