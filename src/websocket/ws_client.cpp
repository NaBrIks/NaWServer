// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Oleg Kozhevnikov

#include <NaWServer/ws_client.h>
#if NAWSERVER_TLS_CLIENT
#include "ws_client_tls.h"
#endif
#include "websocket/wire/frame_codec.h"
#include "websocket/wire/handshake.h"
#include "http/header_validation.h"
#include "detail/ascii.h"
#include "detail/utf8.h"
#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <cstring>
#include <limits>
#include <new>

#if defined(_WIN32)
#include <windows.h>
#include <bcrypt.h>
#elif defined(ESP_PLATFORM)
#include <esp_random.h>
#elif defined(__linux__)
#include <sys/random.h>
#include <cerrno>
#endif

namespace NaWServer
{
	namespace
	{
		using namespace websocket::wire;

		bool systemRandom(void *, std::uint8_t *bytes, std::size_t size)
		{
#if defined(_WIN32)
			return size <= std::numeric_limits<ULONG>::max() &&
			       BCryptGenRandom(nullptr, bytes, static_cast<ULONG>(size), BCRYPT_USE_SYSTEM_PREFERRED_RNG) == 0;
#elif defined(ESP_PLATFORM)
			// The application must enable an ESP entropy source before connecting.
			esp_fill_random(bytes, size);
			return true;
#elif defined(__linux__)
			while(size)
			{
				const auto received = getrandom(bytes, size, 0);
				if(received < 0 && errno == EINTR) continue;

				if(received <= 0) return false;

				bytes += received;
				size -= static_cast<std::size_t>(received);
			}
			return true;
#else
			(void)bytes;
			(void)size;
			return false;
#endif
		}

		std::uint64_t steadyMilliseconds(void *)
		{
			return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
					   std::chrono::steady_clock::now().time_since_epoch()).count());
		}

		bool separate(const void *first, std::size_t first_size, const void *second, std::size_t second_size)
		{
			const auto a = reinterpret_cast<std::uintptr_t>(first);
			const auto b = reinterpret_cast<std::uintptr_t>(second);
			return a < b ? first_size <= b - a : second_size <= a - b;
		}

		std::string_view trim(std::string_view value)
		{
			const auto start = value.find_first_not_of(" \t");
			if(start == std::string_view::npos) return {};

			return value.substr(start, value.find_last_not_of(" \t") - start + 1);
		}

		bool reservedHeader(std::string_view name)
		{
			return detail::asciiEqualIgnoreCase(name, "Host") ||
			       detail::asciiEqualIgnoreCase(name, "Upgrade") ||
			       detail::asciiEqualIgnoreCase(name, "Connection") ||
			       detail::asciiEqualIgnoreCase(name, "Content-Length") ||
			       detail::asciiEqualIgnoreCase(name, "Transfer-Encoding") ||
			       (name.size() >= 14 && detail::asciiEqualIgnoreCase(name.substr(0, 14), "Sec-WebSocket-"));
		}

	}

	struct WSClient::Impl
	{
		tcp::Transport &transport;
		WSClientBuffers buffers;
		WSClientOptions options;
		tcp::Handle handle;
		FrameDecoder decoder;
		bool open = false;
		bool closing = false;
		bool close_attempted = false;
		std::size_t tail_offset = 0, tail_size = 0;
		std::uint64_t message_deadline = 0;
		int native_error = 0;
		int http_status = 0;
#if NAWSERVER_TLS_CLIENT
		std::unique_ptr<detail::WSClientTlsStream> tls;
#endif

		Impl(tcp::Transport &value, WSClientBuffers storage, WSClientOptions configuration)
		  : transport(value), buffers(storage), options(configuration),
		    decoder(storage.message, storage.message_capacity, configuration.message_limit, EndpointRole::Client)
		{
			if(!options.random_bytes) options.random_bytes = systemRandom;

			if(!options.milliseconds) options.milliseconds = steadyMilliseconds;
		}

		std::uint64_t now() const
		{
			return options.milliseconds(options.clock_context);
		}

		std::uint64_t deadline(std::uint32_t timeout) const
		{
			const auto time = now();
			return timeout > std::numeric_limits<std::uint64_t>::max() - time ?
			       std::numeric_limits<std::uint64_t>::max() : time + timeout;
		}

		WSClientResult stop(WSClientError error)
		{
			open = false;
#if NAWSERVER_TLS_CLIENT
			tls.reset();
#endif
			if(handle.valid && !close_attempted)
			{
				close_attempted = true;
				const auto closed = transport.abort(handle);
				if(!closed.released)
				{
					native_error = closed.native_error;
					error = WSClientError::Transport;
				}
			}

			if(handle.valid) error = WSClientError::Transport;

			return {error, native_error, http_status};
		}

		WSClientError wait(bool write, std::uint64_t until)
		{
			const auto time = now();
			if(time >= until) return WSClientError::Timeout;

			const tcp::Interest interest{handle, !write, write};
			tcp::Ready ready;
			const auto remaining = std::min<std::uint64_t>(until - time, 20);
			const auto result = transport.wait(&interest, &ready, 1, static_cast<std::uint32_t>(remaining));
			native_error = result.native_error;
			if(result.status == tcp::WaitStatus::Fatal || result.status == tcp::WaitStatus::InvalidArgument ||
			    result.status == tcp::WaitStatus::InvalidState)
				return WSClientError::Transport;

			if(ready.error)
			{
				native_error = ready.native_error;
				return WSClientError::Transport;
			}

			return WSClientError::None;
		}

		tcp::IoResult read(std::uint8_t *destination, std::size_t capacity, bool &wait_write)
		{
#if NAWSERVER_TLS_CLIENT
			if(tls) return tls->read(destination, capacity, wait_write);
#else
			(void)wait_write;
#endif
			return transport.readSome(handle, destination, capacity);
		}

#if NAWSERVER_TLS_CLIENT
		WSClientResult startTls(const WSClientTlsOptions &configuration, std::uint64_t until)
		{
			tls.reset(new(std::nothrow) detail::WSClientTlsStream);
			if(!tls) return stop(WSClientError::OutOfMemory);

			native_error = tls->begin(configuration, transport, handle);
			if(native_error != 0) return stop(WSClientError::Tls);

			while(now() < until)
			{
				native_error = tls->handshake();
				if(native_error == 0) return {};

				bool wait_write = false;
				if(!detail::WSClientTlsStream::pollDirection(native_error, wait_write))
					return stop(WSClientError::Tls);

				const auto error = wait(wait_write, until);
				if(error != WSClientError::None) return stop(error);
			}
			return stop(WSClientError::Timeout);
		}
#endif

		WSClientResult finishClose(std::uint64_t until)
		{
#if NAWSERVER_TLS_CLIENT
			// RFC 6455 closes first. Send the TLS alert with the remaining
			// close budget, then release the socket without waiting for FIN.
			while(tls && now() < until)
			{
				const int result = tls->closeNotify();
				bool wait_write = false;
				if(!detail::WSClientTlsStream::pollDirection(result, wait_write) ||
				    wait(wait_write, until) != WSClientError::None) break;
			}
#else
			(void)until;
#endif
			return stop(WSClientError::None);
		}

		WSClientError write(const std::uint8_t *bytes, std::size_t size, std::uint64_t until)
		{
			while(size)
			{
				if(now() >= until) return WSClientError::Timeout;

				bool wait_write = true;
#if NAWSERVER_TLS_CLIENT
				const auto sent = tls ? tls->write(bytes, size, wait_write) :
				    transport.writeSome(handle, bytes, size);
#else
				const auto sent = transport.writeSome(handle, bytes, size);
#endif
				native_error = sent.native_error;
				if(sent.status == tcp::IoStatus::Progress)
				{
					if(!sent.size || sent.size > size) return WSClientError::Transport;

					bytes += sent.size;
					size -= sent.size;
				}
				else if(sent.status == tcp::IoStatus::WouldBlock || sent.status == tcp::IoStatus::Interrupted)
				{
					const auto error = wait(wait_write, until);
					if(error != WSClientError::None) return error;
				}
				else return WSClientError::Transport;
			}
			return WSClientError::None;
		}

		WSClientResult send(std::uint8_t opcode, ByteView payload, std::uint64_t until)
		{
			if(!open || (closing && opcode != 8 && opcode != 10)) return {WSClientError::InvalidState};

			if(payload.size() && !payload.data()) return {WSClientError::InvalidArgument};

			if(payload.size() && !separate(payload.data(), payload.size(), buffers.transmit, buffers.transmit_capacity))
				return {WSClientError::InvalidArgument};

			if(!(opcode & 8) && payload.size() > options.message_limit) return {WSClientError::MessageTooLarge};

			std::array<std::uint8_t, 4> mask;
			if(!options.random_bytes(options.random_context, mask.data(), mask.size()))
				return stop(WSClientError::Entropy);

			FrameHeader header;
			if(!makeMaskedFrameHeader(opcode, payload.size(), mask, header)) return {WSClientError::InvalidArgument};

			auto error = write(header.bytes.data(), header.size, until);
			for(std::size_t offset = 0; error == WSClientError::None && offset < payload.size();)
			{
				const auto size = std::min(buffers.transmit_capacity, payload.size() - offset);
				for(std::size_t index = 0; index < size; ++index)
					buffers.transmit[index] = payload.data()[offset + index] ^ mask[(offset + index) & 3];
				error = write(buffers.transmit, size, until);
				offset += size;
			}
			return error == WSClientError::None ? WSClientResult{} : stop(error);
		}

		bool validateResponse(std::string_view response, std::string_view accept, const char *protocol)
		{
			const auto first_end = response.find("\r\n");
			if(first_end == std::string_view::npos) return false;

			const auto status = response.substr(0, first_end);
			if(status.size() < 13 || status.substr(0, 9) != "HTTP/1.1 " ||
			    status[9] < '0' || status[9] > '9' || status[10] < '0' || status[10] > '9' ||
			    status[11] < '0' || status[11] > '9' ||
			    (status[12] != ' ' || !detail::isValidHeaderValue(status.substr(13))))
				return false;

			http_status = (status[9] - '0') * 100 + (status[10] - '0') * 10 + status[11] - '0';
			if(http_status != 101) return false;

			bool upgrade = false, connection = false, accepted = false, selected = false;
			std::size_t start = first_end + 2;
			while(start + 2 < response.size())
			{
				const auto end = response.find("\r\n", start);
				if(end == std::string_view::npos) return false;

				if(end == start) break;

				const auto line = response.substr(start, end - start);
				const auto colon = line.find(':');
				if(colon == std::string_view::npos) return false;

				const auto name = line.substr(0, colon);
				const auto value = trim(line.substr(colon + 1));
				if(!detail::isValidHeaderName(name) || !detail::isValidHeaderValue(value)) return false;

				if(detail::asciiEqualIgnoreCase(name, "Upgrade"))
					upgrade = upgrade || hasHeaderToken(value, "websocket");
				else if(detail::asciiEqualIgnoreCase(name, "Connection"))
					connection = connection || hasHeaderToken(value, "upgrade");
				else if(detail::asciiEqualIgnoreCase(name, "Sec-WebSocket-Accept"))
				{
					if(accepted || value != accept) return false;

					accepted = true;
				}
				else if(detail::asciiEqualIgnoreCase(name, "Sec-WebSocket-Protocol"))
				{
					if(selected || !protocol || value != protocol) return false;

					selected = true;
				}
				else if(detail::asciiEqualIgnoreCase(name, "Sec-WebSocket-Extensions") ||
				    detail::asciiEqualIgnoreCase(name, "Content-Length") ||
				    detail::asciiEqualIgnoreCase(name, "Transfer-Encoding")) return false;

				start = end + 2;
			}
			return upgrade && connection && accepted && (!protocol || selected);
		}

		WSClientResult handshake(const WSClientEndpoint &endpoint, std::uint64_t until)
		{
			std::array<std::uint8_t, 16> nonce;
			char key[25], accept[29], port[6];
			if(!options.random_bytes(options.random_context, nonce.data(), nonce.size()))
				return stop(WSClientError::Entropy);

			if(!makeWebSocketKey(nonce, key, sizeof(key)) || !makeWebSocketAccept(key, accept, sizeof(accept)))
				return stop(WSClientError::Handshake);

			std::size_t used = 0;
			auto append = [&](std::string_view text)
				{
					if(text.size() > buffers.handshake_capacity - used) return false;

					std::memcpy(buffers.handshake + used, text.data(), text.size());
					used += text.size();
					return true;
				};
			if(!append("GET ") || !append(endpoint.path) || !append(" HTTP/1.1\r\nHost: "))
				return stop(WSClientError::InvalidArgument);

			if(endpoint.host)
			{
				if(!append(endpoint.host)) return stop(WSClientError::InvalidArgument);
			}
			else
			{
				const auto number = std::to_chars(port, port + sizeof(port), endpoint.port);
				if(!append(endpoint.address) || !append(":") ||
				    !append({port, static_cast<std::size_t>(number.ptr - port)}))
					return stop(WSClientError::InvalidArgument);
			}

			if(!append(
					"\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Version: 13\r\nSec-WebSocket-Key: ")
			    ||
			    !append(key) || !append("\r\n")) return stop(WSClientError::InvalidArgument);

			if(endpoint.subprotocol &&
			    (!append("Sec-WebSocket-Protocol: ") || !append(endpoint.subprotocol) || !append("\r\n")))
				return stop(WSClientError::InvalidArgument);

			for(std::size_t index = 0; index < endpoint.header_count; ++index)
			{
				const auto &header = endpoint.headers[index];
				if(!append(header.name) || !append(": ") || !append(header.value) || !append("\r\n"))
					return stop(WSClientError::InvalidArgument);
			}
			if(!append("\r\n")) return stop(WSClientError::InvalidArgument);

			auto error = write(reinterpret_cast<const std::uint8_t *>(buffers.handshake), used, until);
			if(error != WSClientError::None) return stop(error);

			used = 0;
			for(;;)
			{
				if(now() >= until) return stop(WSClientError::Timeout);

				if(used == buffers.handshake_capacity) return stop(WSClientError::Handshake);

				bool wait_write = false;
				const auto incoming = read(reinterpret_cast<std::uint8_t *>(buffers.handshake) + used,
				        buffers.handshake_capacity - used, wait_write);
				native_error = incoming.native_error;
				if(incoming.status == tcp::IoStatus::Progress)
				{
					if(!incoming.size || incoming.size > buffers.handshake_capacity - used)
						return stop(WSClientError::Transport);

					used += incoming.size;
					const std::string_view head(buffers.handshake, used);
					const auto end = head.find("\r\n\r\n");
					if(end == std::string_view::npos) continue;

					if(!validateResponse(head.substr(0, end + 4), accept, endpoint.subprotocol))
						return stop(WSClientError::Handshake);

					tail_offset = end + 4;
					tail_size = used - tail_offset;
					open = true;
					return {};
				}

				if(incoming.status != tcp::IoStatus::WouldBlock && incoming.status != tcp::IoStatus::Interrupted)
					return stop(WSClientError::Handshake);

				error = wait(wait_write, until);
				if(error != WSClientError::None) return stop(error);
			}
		}

	};

	WSClient::WSClient(tcp::Transport &transport, WSClientBuffers buffers, WSClientOptions options)
	  : transport_(transport), buffers_(buffers), options_(options)
	{
	}

	WSClient::~WSClient()
	{
		(void)abort();
	}

	WSClientResult WSClient::connect(const WSClientEndpoint &endpoint)
	{
		if(impl_ && impl_->handle.valid) return {WSClientError::InvalidState};

		if(!endpoint.address || !*endpoint.address || !endpoint.port || !endpoint.path || endpoint.path[0] != '/' ||
		    !buffers_.message || !buffers_.handshake || !buffers_.transmit || !buffers_.transmit_capacity ||
		    buffers_.handshake_capacity < 256 || !options_.message_limit ||
		    options_.message_limit > buffers_.message_capacity ||
		    !options_.connect_timeout_ms || !options_.io_timeout_ms || !options_.message_timeout_ms ||
		    !options_.close_timeout_ms ||
		    !separate(buffers_.message, buffers_.message_capacity, buffers_.handshake, buffers_.handshake_capacity) ||
		    !separate(buffers_.message, buffers_.message_capacity, buffers_.transmit, buffers_.transmit_capacity) ||
		    !separate(buffers_.handshake, buffers_.handshake_capacity, buffers_.transmit, buffers_.transmit_capacity) ||
		    (endpoint.header_count && !endpoint.headers))
			return {WSClientError::InvalidArgument};

		for(const unsigned char character : std::string_view(endpoint.path))
			if(character <= 32 || character >= 127 || character == '#') return {WSClientError::InvalidArgument};

		if(endpoint.host)
		{
			if(!*endpoint.host) return {WSClientError::InvalidArgument};

			for(const unsigned char character : std::string_view(endpoint.host))
				if(character <= 32 || character >= 127) return {WSClientError::InvalidArgument};
		}

		if(endpoint.subprotocol && !detail::isValidHeaderName(endpoint.subprotocol))
			return {WSClientError::InvalidArgument};

		for(std::size_t index = 0; index < endpoint.header_count; ++index)
			if(!detail::isValidHeaderName(endpoint.headers[index].name) ||
			    !detail::isValidHeaderValue(endpoint.headers[index].value) ||
			    reservedHeader(endpoint.headers[index].name))
				return {WSClientError::InvalidArgument};

#if NAWSERVER_TLS_CLIENT
		if(endpoint.tls && !detail::WSClientTlsStream::validOptions(*endpoint.tls))
			return {WSClientError::InvalidArgument};
#endif

		impl_.reset(new(std::nothrow) Impl(transport_, buffers_, options_));
		if(!impl_) return {WSClientError::OutOfMemory};

		const auto until = impl_->deadline(options_.connect_timeout_ms);
		const auto connection = transport_.openConnection(endpoint.address, endpoint.port);
		impl_->handle = connection.handle;
		impl_->close_attempted = connection.cleanup.has_value();
		impl_->native_error = connection.native_error;
		if(connection.status != tcp::Status::Ok && connection.status != tcp::Status::WouldBlock)
			return impl_->stop(WSClientError::Connect);

		if(!impl_->handle.valid) return impl_->stop(WSClientError::Transport);

		if(connection.status == tcp::Status::WouldBlock)
		{
			for(;;)
			{
				const auto error = impl_->wait(true, until);
				if(error != WSClientError::None) return impl_->stop(error);

				const auto complete = transport_.finishConnection(impl_->handle);
				impl_->native_error = complete.native_error;
				if(complete.status == tcp::Status::Ok) break;

				if(complete.status != tcp::Status::WouldBlock && complete.status != tcp::Status::Interrupted)
					return impl_->stop(WSClientError::Connect);
			}
		}

#if NAWSERVER_TLS_CLIENT
		if(endpoint.tls)
		{
			const auto secured = impl_->startTls(*endpoint.tls, until);
			if(!secured) return secured;
		}
#endif
		return impl_->handshake(endpoint, until);
	}

	bool WSClient::connected() const
	{
		return impl_ && impl_->open && !impl_->closing;
	}

	WSClientResult WSClient::sendText(std::string_view text)
	{
		if(!connected()) return {WSClientError::InvalidState};

		if(!detail::validUtf8(text)) return {WSClientError::InvalidArgument};

		return impl_->send(1, {reinterpret_cast<const std::uint8_t *>(text.data()), text.size()},
		           impl_->deadline(options_.io_timeout_ms));
	}

	WSClientResult WSClient::sendBinary(ByteView bytes)
	{
		if(!connected()) return {WSClientError::InvalidState};

		return impl_->send(2, bytes, impl_->deadline(options_.io_timeout_ms));
	}

	WSClientResult WSClient::ping(ByteView bytes)
	{
		if(!connected()) return {WSClientError::InvalidState};

		return impl_->send(9, bytes, impl_->deadline(options_.io_timeout_ms));
	}

	WSClientEvent WSClient::receive(std::uint32_t timeout_ms)
	{
		if(!impl_ || !impl_->open) return {WSClientEventType::Error, {}, 0, WSClientError::InvalidState};

		const auto until = impl_->deadline(timeout_ms);
		auto failure = [&](WSClientError error, std::uint16_t code = 0)
			{
				if(code && !impl_->closing)
				{
					const std::uint8_t payload[]{static_cast<std::uint8_t>(code >> 8), static_cast<std::uint8_t>(code)};
					(void)impl_->send(8, {payload, sizeof(payload)}, impl_->deadline(options_.close_timeout_ms));
				}

				const auto stopped = impl_->stop(error);
				return WSClientEvent{WSClientEventType::Error, {}, code, stopped.error};
			};
		bool first_attempt = true;
		for(;;)
		{
			if(impl_->message_deadline && impl_->now() >= impl_->message_deadline)
				return failure(WSClientError::Timeout);

			if(impl_->now() >= until && !(first_attempt && timeout_ms == 0)) return {};

			first_attempt = false;
			DecodeResult decoded;
			if(impl_->tail_size)
			{
				decoded = impl_->decoder.consume(reinterpret_cast<const std::uint8_t *>(buffers_.handshake) +
				        impl_->tail_offset, impl_->tail_size);
				impl_->tail_offset += decoded.consumed;
				impl_->tail_size -= decoded.consumed;
			}
			else
			{
				const auto destination = impl_->decoder.writable();
				if(!destination.data || !destination.size) return failure(WSClientError::Protocol);

				bool wait_write = false;
				const auto read = impl_->read(destination.data, destination.size, wait_write);
				impl_->native_error = read.native_error;
				if(read.status == tcp::IoStatus::WouldBlock || read.status == tcp::IoStatus::Interrupted)
				{
					if(timeout_ms == 0) return {};

					const auto wait_until = impl_->message_deadline ? std::min(until, impl_->message_deadline) : until;
					const auto error = impl_->wait(wait_write, wait_until);
					if(error == WSClientError::Timeout) continue;

					if(error != WSClientError::None) return failure(error);

					continue;
				}

				if(read.status == tcp::IoStatus::PeerClosed) return failure(WSClientError::PeerClosed);

				if(read.status != tcp::IoStatus::Progress || !read.size || read.size > destination.size)
					return failure(WSClientError::Transport);

				decoded = impl_->decoder.commit(read.size);
			}

			if(!impl_->message_deadline) impl_->message_deadline = impl_->deadline(options_.message_timeout_ms);

			switch(decoded.status)
			{
			case DecodeStatus::NeedMore: break;
			case DecodeStatus::Message:
				impl_->message_deadline = 0;
				return {decoded.binary ? WSClientEventType::Binary : WSClientEventType::Text, decoded.payload};
			case DecodeStatus::Ping:
			{
				if(!impl_->decoder.messageInProgress()) impl_->message_deadline = 0;

				const auto control_deadline = impl_->closing ? until : impl_->deadline(options_.io_timeout_ms);
				const auto sent = impl_->send(10, decoded.payload, control_deadline);
				if(!sent) return failure(sent.error);

				break;
			}
			case DecodeStatus::Pong:
				if(!impl_->decoder.messageInProgress()) impl_->message_deadline = 0;

				return {WSClientEventType::Pong, decoded.payload};
			case DecodeStatus::Close:
			{
				const auto close_until = impl_->closing ? until : impl_->deadline(options_.close_timeout_ms);
				if(!impl_->closing)
				{
					const auto replied = impl_->send(8, decoded.payload, close_until);
					if(!replied) return failure(replied.error);
				}

				const auto stopped = impl_->finishClose(close_until);
				if(!stopped) return failure(stopped.error);

				return {WSClientEventType::Closed, decoded.payload, decoded.close_code};
			}
			case DecodeStatus::Error:
				return failure(decoded.close_code == 1009 ? WSClientError::MessageTooLarge : WSClientError::Protocol,
				           decoded.close_code);
			case DecodeStatus::InvalidState: return failure(WSClientError::Protocol);
			}
		}
	}

	WSClientResult WSClient::close(std::uint16_t code)
	{
		if(!connected() || !validCloseCode(code)) return {WSClientError::InvalidArgument};

		const auto until = impl_->deadline(options_.close_timeout_ms);
		const std::uint8_t payload[]{static_cast<std::uint8_t>(code >> 8), static_cast<std::uint8_t>(code)};
		const auto sent = impl_->send(8, {payload, sizeof(payload)}, until);
		if(!sent) return sent;

		impl_->closing = true;
		impl_->message_deadline = 0;
		while(impl_->open)
		{
			const auto time = impl_->now();
			if(time >= until) break;

			const auto event = receive(static_cast<std::uint32_t>(until - time));
			if(event.type == WSClientEventType::Closed) return {};

			if(event.type == WSClientEventType::Error) return {event.error, impl_->native_error};
		}
		return impl_->stop(WSClientError::Timeout);
	}

	tcp::Handle WSClient::takeUnclosedHandle()
	{
		if(!impl_ || impl_->open || !impl_->close_attempted) return {};

		const auto handle = impl_->handle;
		impl_->handle = {};
		return handle;
	}

	WSClientResult WSClient::abort()
	{
		return impl_ ? impl_->stop(WSClientError::None) : WSClientResult{};
	}

}
