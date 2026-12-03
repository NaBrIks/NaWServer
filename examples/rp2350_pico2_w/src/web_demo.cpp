#include "web_demo.hpp"
#include "storage.hpp"
#include "demo_assets.hpp"
#include "api_keys.hpp"
#include "pico_transport.hpp"
#include "showcase_api.hpp"
#include <NaWServer/backends/tcp.h>
#include <NaWServer/http_server.h>
#include <NaWServer/handler_middleware.h>
#include <NaWServer/route.h>
#include <NaWServer/request.h>
#include <NaWServer/websocket.h>
#include <FreeRTOS.h>
#include <task.h>
#include "pico/time.h"
#include "lwip/opt.h"
#include <array>
#include <atomic>
#ifndef NAWSERVER_DEMO_FILE_READERS
#define NAWSERVER_DEMO_FILE_READERS 2
#endif
#include <cstdio>
#include <cstring>

#if NAWSERVER_DEMO_RP_HDMI
#include "access.hpp"
#include "nabootloader/rp2350.h"
#include "image_id.h"
namespace rp_demo::video
{
	NaWServer::SendResult status(NaWServer::Response &);
	NaWServer::SendResult configure(NaWServer::Request &, NaWServer::Response &);
	NaWServer::SendResult configure_neon(NaWServer::Request &, NaWServer::Response &);
}
#endif
namespace rp_demo
{
	using namespace NaWServer;
	namespace
	{
		tcp::PicoTransport transport;
		TcpOptions makeOptions()
		{
			TcpOptions options;
			options.bind_address = "0.0.0.0";
			options.port = http_port;
			options.backlog = 4;
			options.http_memory.enabled = true;
			options.http_memory.initial_requests = NAWSERVER_DEMO_HTTP_INITIAL_REQUESTS;
            options.http_memory.reserved_requests = NAWSERVER_DEMO_HTTP_RESERVED_REQUESTS;
			options.http_memory.maximum_requests = NAWSERVER_DEMO_HTTP_MAXIMUM_REQUESTS;
			options.managed.header_bytes = 2048;
			options.managed.response_body_bytes = 8192; // Match the demo CBOR writer capacity.
			options.keep_alive.enabled = true;
			options.keep_alive.maximum_idle = 1;
			options.max_websocket_clients = NAWSERVER_DEMO_SHARED_CLIENTS;
			options.websocket_tx_block_size = 4096;
			options.websocket_tx_blocks = 4;
			// HTTP workspaces plus up to four lazy 16 KiB WS arenas. TX has its own 32 KiB budget.
			options.buffer_memory.max_bytes = 160 * 1024;
			options.transmission.enabled = true;
			options.transmission.block_bytes = 4 * TCP_MSS;
			options.transmission.step_bytes = TCP_MSS;
			options.transmission.maximum_bytes = 16 * 1024;
			options.transmission.maximum_blocks = 6;
			return options;
		}
		TcpHttpBackend backend(transport, makeOptions());
		FixedBasicAuthenticator users("demo", "showcase-only", 1);
		AuthMiddleware authentication(users);
		AccessMiddleware authorization;
		auto private_chain = makeHeaderChain(authentication, authorization);
		WebSocketLimits makeWebSocketLimits()
		{
			WebSocketLimits limits;
			limits.max_message_size = 4096;
			limits.max_pending_messages = 2;
			limits.max_clients = websocket_client_limit;
			limits.max_pending_bytes = 8192;
			return limits;
		}
		WebSocketEndpoint websocket("/ws", makeWebSocketLimits());

		struct AssetReader
		{
			lfs_file_t file{};
			std::atomic<bool> active{false};
		};
		static_assert(NAWSERVER_DEMO_FILE_READERS > 0);
		std::array<AssetReader, NAWSERVER_DEMO_FILE_READERS> asset_readers;

		class AssetHandler final : public HandlerBase
		{
			static BodyReadResult readAsset(void *context, std::size_t offset, std::uint8_t *bytes, std::size_t capacity)
			{
				std::size_t size = 0;
				return storage().readPart(static_cast<AssetReader *>(context)->file, offset, bytes, capacity, size) ?
				    BodyReadResult{size ? BodyReadStatus::Data : BodyReadStatus::End, size} :
				    BodyReadResult{BodyReadStatus::TransportError, 0};
			}
			static void releaseAsset(void *context)
			{
				auto &reader = *static_cast<AssetReader *>(context);
				storage().closeRead(reader.file);
				reader.active.store(false, std::memory_order_release);
			}
		public:
			RouteDescriptors routes() const override
			{
				static const auto descriptors = []
				{
					constexpr std::size_t count = sizeof(seed_assets) / sizeof(seed_assets[0]);
					std::array<RouteDescriptor, count * 2 + 2> values{};
					for(std::size_t i = 0; i < count; ++i)
					{
						values[i * 2] = {seed_assets[i].path, HttpMethod::Get};
						values[i * 2 + 1] = {seed_assets[i].path, HttpMethod::Head};
					}
					values[count * 2] = {"/", HttpMethod::Get};
					values[count * 2 + 1] = {"/", HttpMethod::Head};
					return values;
				}();
				return {descriptors.data(), descriptors.size()};
			}

			void handleRequest(Request *request, Response &response) override
			{
				const auto path = request->path() == "/" ? std::string_view("/index.html") : request->path();
				for(const auto &asset : seed_assets)
				{
					if(path != asset.path) continue;

					#if NAWSERVER_DEMO_RP_HDMI
                    if(response.header("Content-Encoding", "gzip") == SendResult::Ok &&
                       response.header("Vary", "Accept-Encoding") == SendResult::Ok)
                        (void)response.sendImmutable(200, asset.mime, {asset.bytes, asset.size});
                    return;
#else
                    AssetReader *reader = nullptr;
					for(auto &candidate : asset_readers)
					{
						bool free = false;
						if(candidate.active.compare_exchange_strong(free, true, std::memory_order_acquire))
						{
							reader = &candidate;
							break;
						}
					}
					if(!reader)
					{
						(void)response.text(503, "File readers busy");
						return;
					}
					if(response.header("Content-Encoding", "gzip") != SendResult::Ok ||
						response.header("Vary", "Accept-Encoding") != SendResult::Ok)
					{
						reader->active.store(false, std::memory_order_release);
						return;
					}
					reader->file = {};
					std::size_t size = 0;
					if(storage().openRead(asset.storage_path, reader->file, size))
						(void)response.sendOwnedSource(200, asset.mime, {{reader, size, readAsset}, releaseAsset});
					else
					{
						reader->active.store(false, std::memory_order_release);
						// Recovery UI remains available when FS is not initialized.
						(void)response.sendImmutable(200, asset.mime, {asset.bytes, asset.size});
					}
					return;
#endif
				}
			}
		} asset_handler;

		SendResult status(Response &response)
		{
			char report[768];
			const auto used_bytes = storage().filesystemUsedBytes();
#if !NAWSERVER_DEMO_RP_HDMI
			const auto settings = storage().settings();
#endif
			const int size = std::snprintf(report, sizeof(report),
				"{\"ok\":true,\"board\":\"Pico 2 W\",\"rtos\":\"FreeRTOS\","
#if NAWSERVER_DEMO_RP_HDMI
				"\"bootloader\":true,\"bootloader_key_required\":%s,"
#endif
				"\"uptime_ms\":%llu,\"rtos_free_heap\":%u,\"rtos_min_heap\":%u,"
				"\"fs_mounted\":%s,\"fs_bytes\":%u,\"fs_used_bytes\":%u,"
				"\"fs_free_bytes\":%u,"
#if NAWSERVER_DEMO_RP_HDMI
				"\"nvs_bytes\":%u,\"name\":\"Pico 2 W\"}",
#else
				"\"nvs_bytes\":%u,\"nvs_generation\":%llu,\"boot_count\":%u,\"save_count\":%u,\"name\":\"%s\"}",
#endif
#if NAWSERVER_DEMO_RP_HDMI
				nb::web::accessKeyRequired() ? "true" : "false",
#endif
				static_cast<unsigned long long>(time_us_64() / 1000),
				unsigned(xPortGetFreeHeapSize()), unsigned(xPortGetMinimumEverFreeHeapSize()),
				storage().filesystemMounted() ? "true" : "false", unsigned(filesystem_bytes),
				unsigned(used_bytes), storage().filesystemMounted() ? unsigned(filesystem_bytes - used_bytes) : 0u,
#if NAWSERVER_DEMO_RP_HDMI
				unsigned(NB_NVS_SIZE));
#else
				unsigned(settings_bytes), static_cast<unsigned long long>(storage().settingsGeneration()),
				unsigned(settings.boot_count), unsigned(settings.save_count), settings.name);
#endif
			if(size < 0 || std::size_t(size) >= sizeof(report)) return response.text(500, "Status capacity exceeded");
			return response.send(200, "application/json", {reinterpret_cast<const std::uint8_t *>(report), std::size_t(size)});
		}

		SendResult echo(Request &request, Response &response)
		{
			if(!request.body().empty()) return response.send(200, "application/octet-stream", request.body());
			const auto value = request.parameter("value").value_or(std::string_view{});
			return response.send(200, "application/octet-stream", {reinterpret_cast<const std::uint8_t *>(value.data()), value.size()});
		}

		SendResult parameters(Request &request, Response &response)
		{
			const auto value = request.parameter("value").value_or(std::string_view{});
			return response.send(200, "text/plain; charset=utf-8",
				{reinterpret_cast<const std::uint8_t *>(value.data()), value.size()});
		}

		SendResult privatePage(Response &response)
		{
			return response.text(200, "private");
		}
		SendResult redirect(Response &response)
		{
			return response.redirect("/#lab");
		}

#if !NAWSERVER_DEMO_RP_HDMI
		SendResult saveSettings(Request &request, Response &response)
		{
			auto settings = storage().settings();
			if(const auto name = request.parameter("name"))
			{
				if(name->empty() || name->size() >= sizeof(settings.name)) return response.text(400, "Invalid name length");
				for(const auto character : *name)
					if(static_cast<unsigned char>(character) < 32 || character == '"' || character == '\\')
						return response.text(400, "Invalid name character");
				std::memcpy(settings.name, name->data(), name->size());
				settings.name[name->size()] = 0;
			}
			++settings.save_count;
			if(!storage().saveSettings(settings)) return response.text(500, "NVS commit failed");
			return status(response);
		}
#endif

		        #if NAWSERVER_DEMO_API_KEYS
        auto keys_handler = [](Context &context){ return api_keys.http(context); };
        Route keys_get("/api/v2/keys", HttpMethod::Get, EndpointRef(keys_handler), {}, AccessPolicy::authenticated(), {}, private_chain);
        Route keys_post("/api/v2/keys", HttpMethod::Post, EndpointRef(keys_handler), {}, AccessPolicy::authenticated(), {}, private_chain);
        Admission<NAWSERVER_DEMO_SHARED_CLIENTS> client_policy(nawserver_demo_keys::admissionOptions());
        std::uint64_t keyClock(){return time_us_64()/1000;}
        AdmissionMiddleware key_admission(AdmissionRef(client_policy),keyClock,"X-Client-Key",nawserver_demo_keys::Service::resolve,&api_keys,true);
        auto global_chain=makeHeaderChain(key_admission);
#else
        HeaderPipeline global_chain{};
#endif
        Route health_route("/health", HttpMethod::Get, status);
		Route info_route("/api/v2/info", HttpMethod::Get, showcase::info);
		Route summary_route("/api/v2/summary", HttpMethod::Get, showcase::summary);
		Route tasks_route("/api/v2/tasks", HttpMethod::Get, showcase::tasks);
		Route api_echo_route("/api/v2/echo", HttpMethod::Any, showcase::echo);
		Route stream_route("/api/v2/stream", HttpMethod::Get, showcase::stream);
		Route redirect_route("/go", HttpMethod::Get, redirect);
		Route auth_route("/api/v2/auth/status", HttpMethod::Get, privatePage, {}, AccessPolicy::require(1), {}, private_chain);
		Route admin_route("/api/v2/auth/admin", HttpMethod::Get, privatePage, {}, AccessPolicy::require(2), {}, private_chain);
		Route led_route("/api/v2/led", HttpMethod::Post, showcase::command, {}, AccessPolicy::require(1), {}, private_chain);
		Route experiments_route("/api/v2/experiments", HttpMethod::Post, showcase::command, {}, AccessPolicy::require(1), {}, private_chain);
		Route control_route("/api/v2/control", HttpMethod::Post, showcase::command, {}, AccessPolicy::require(1), {}, private_chain);
		Route status_route("/api/status", HttpMethod::Get, status);
		Route storage_route("/api/storage", HttpMethod::Get, status);
#if !NAWSERVER_DEMO_RP_HDMI
		Route settings_route("/api/settings", HttpMethod::Get, status);
		Route save_route("/api/settings", HttpMethod::Post, saveSettings);
#endif
		Route echo_route("/echo", HttpMethod::Post, echo);
		Route parameters_route("/parameters", HttpMethod::Any, parameters);
		Route private_route("/private", HttpMethod::Get, privatePage, {}, AccessPolicy::authenticated(), {}, private_chain);
		#if NAWSERVER_DEMO_RP_HDMI
		__attribute__((used, section(".embedded_block"), aligned(4)))
		const char hdmi_image_id[] = NABOOTLOADER_HDMI_IMAGE_ID;

		SendResult enterBootloader(Request &request, Response &response)
		{
			if(!nb::web::authorized(request.header(nb::web::key_header).value_or("")))
				return response.text(403, "Update key rejected");
			const auto alarm = add_alarm_in_ms(1000, [](alarm_id_t, void *) -> int64_t
			{
				nb_rp2350_request_service();
				return 0;
			}, nullptr, true);
			if(alarm <= 0)
				return response.text(503, "Could not schedule reset");
			return response.text(202, "/bootloader");
		}

		Route enter_bootloader(nb::web::enter_path, HttpMethod::Post, enterBootloader);
		Route video_status("/api/rp/video", HttpMethod::Get, video::status);
		Route video_config("/api/rp/video", HttpMethod::Post, video::configure, {}, AccessPolicy::require(1), {}, private_chain);
		Route neon_config("/api/rp/video/neon", HttpMethod::Post, video::configure_neon, {}, AccessPolicy::require(1), {}, private_chain);
#endif
		HandlerBase *const handlers[]{
#if NAWSERVER_DEMO_RP_HDMI
			&video_status, &video_config, &neon_config, &enter_bootloader,
#endif
#if NAWSERVER_DEMO_API_KEYS
            &keys_get,&keys_post,
#endif
            &health_route, &status_route, &storage_route,
			&info_route, &summary_route, &tasks_route, &api_echo_route, &stream_route, &redirect_route,
			&auth_route, &admin_route, &led_route, &experiments_route, &control_route,
#if !NAWSERVER_DEMO_RP_HDMI
			&settings_route, &save_route,
#endif
			&echo_route, &parameters_route, &private_route, &websocket,

			&asset_handler};
		HttpLimits makeLimits()
		{
			HttpLimits limits;
			limits.max_connections = http_connection_limit;
            limits.max_body_size = NAWSERVER_DEMO_HTTP_BODY_BYTES;
			limits.max_header_bytes = 2048;
			limits.max_headers = 24;
			limits.max_target_size = 512;
			return limits;
		}
		HttpServer server(backend, handlers, makeLimits(), {}, {}, global_chain);
	}

	NaWServer::tcp::TransmissionStats transmissionSnapshot()
	{
		return backend.transmissionStats();
	}

	bool startWebServer()
	{
#if NAWSERVER_DEMO_RP_HDMI
		if(!nb::web::initializeAccessKey())
			printf("Bootloader access settings unavailable\n");
#endif
		#if NAWSERVER_DEMO_API_KEYS
        printf("KEY_STORE_READY=%u\n",api_keys.initialize());
#endif
        printf("WEB configure callbacks\n");
		websocket.onMessage(showcase::message);
		printf("WEB start transport\n");
		if(transport.start().status != tcp::Status::Ok) return false;
		printf("WEB start HTTP\n");
		const auto result = server.begin();
		printf("HTTP_START result=%d port=%u\n", int(result), unsigned(http_port));
		return result == HttpError::Ok;
	}

	void pollWebDemo()
	{
		showcase::poll(websocket);
	}
}
