// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Oleg Kozhevnikov

#include <NaWServer/backends/tls_transport.h>
#include <NaWServer/detail/synchronization.h>
#include "../tcp/platform/worker.h"
#include "mbedtls_session.h"
#include <algorithm>
#include <array>
#include <cstdlib>
#include <new>

namespace NaWServer::tcp
{

	namespace
	{
		using NaWServer::detail::LockGuard;
		using NaWServer::detail::Mutex;
		using detail::MbedTlsServerContext;
		using detail::MbedTlsSession;
		using detail::sleepTcpWorker;
		using detail::tcpMilliseconds;

		constexpr std::size_t session_limit = 16;
		enum class Phase { Free, Handshake, Ready, Active, PendingClose, ActiveClose };
		enum class Need { None, Read, Write };

		bool sameHandle(Handle left, Handle right)
		{
			return left.valid && right.valid && left.value == right.value;
		}

		Need needFrom(int result)
		{
			if(result == MBEDTLS_ERR_SSL_WANT_READ) return Need::Read;
			if(result == MBEDTLS_ERR_SSL_WANT_WRITE) return Need::Write;
			return Need::None;
		}

		void addNeed(Interest &interest, Need need)
		{
			interest.read |= need == Need::Read;
			interest.write |= need == Need::Write;
		}

		bool matchesNeed(const Ready &state, Need need)
		{
			return (need == Need::Read && state.readable) || (need == Need::Write && state.writable);
		}

		OperationResult loadCredentials(TlsCertificateBytes certificate, TlsCertificateBytes private_key,
		    std::unique_ptr<MbedTlsServerContext> &destination)
		{
			if(!certificate.data || !certificate.size || !private_key.data || !private_key.size)
				return {Status::InvalidArgument};

			auto candidate = std::unique_ptr<MbedTlsServerContext>(new(std::nothrow) MbedTlsServerContext);
			if(!candidate) return {Status::Fatal, MBEDTLS_ERR_SSL_ALLOC_FAILED};

			const int result = candidate->configure(certificate.data, certificate.size, private_key.data,
			        private_key.size);
			if(result) return {Status::Fatal, result};

			destination = std::move(candidate);
			return {Status::Ok};
		}

		struct Slot
		{
			Handle handle;
			std::unique_ptr<MbedTlsSession> session;
			Phase phase = Phase::Free;
			Need handshake_need = Need::Read, read_need = Need::None, write_need = Need::None;
			std::uint64_t handshake_deadline = 0;
			std::uintptr_t write_address = 0;
			std::size_t write_size = 0, credentials_index = 0;
			bool sent_notify = false, peer_closed = false;
			CloseResult cleanup;
			int error = 0;

			void addInterest(Interest &native, const Interest &requested) const
			{
				// Only a reader waiting to emit TLS control data or a pending
				// write owns the next call into the SSL context.
				if(write_need != Need::None)
				{
					if(requested.write) addNeed(native, write_need);
				}
				else if(read_need == Need::Write)
				{
					if(requested.read) addNeed(native, read_need);
				}
				else
				{
					native.read |= requested.read;
					native.write |= requested.write;
				}
			}

			Ready readyFor(const Interest &requested, Ready native) const
			{
				if(native.error) return {false, false, true, native.native_error};
				if(write_need != Need::None)
					return {false, requested.write && matchesNeed(native, write_need)};
				if(read_need == Need::Write)
					return {requested.read && native.writable, false};
				// More application bytes (or a peer alert) can already be
				// buffered inside Mbed TLS when the socket itself is idle.
				return {requested.read && (native.readable || (peer_closed || session->hasPendingInput())),
				        requested.write && native.writable};
			}
		};
	}

	struct TlsTransport::Impl
	{
		std::array<std::unique_ptr<MbedTlsServerContext>, 2> credentials;
		std::size_t current_credentials = 0;
		Mutex mutex;
		Handle listener;
		std::array<Slot, session_limit> slots;
		std::uint16_t max_sessions = 0, max_handshakes = 0;
		std::uint32_t handshake_timeout_ms = 0;

		Slot *find(Handle handle)
		{
			for(auto &slot : slots)
				if(sameHandle(slot.handle, handle)) return &slot;

			return nullptr;
		}

		bool acceptReady() const
		{
			for(const auto &slot : slots)
				if(slot.phase == Phase::Ready || slot.phase == Phase::PendingClose) return true;

			return false;
		}

		void releaseUnusedCredentials()
		{
			const auto previous = 1 - current_credentials;
			for(const auto &slot : slots)
				if(slot.session && slot.credentials_index == previous) return;

			credentials[previous].reset();
		}

		void reject(Transport &native, Slot &slot, int error)
		{
			slot.session.reset();
			releaseUnusedCredentials();
			slot.cleanup = native.abort(slot.handle);
			if(slot.cleanup.released) slot = {};
			else
			{
				slot.phase = Phase::PendingClose;
				slot.error = error;
			}
		}

		void expire(Transport &native, std::uint64_t now)
		{
			for(auto &slot : slots)
				if(slot.phase == Phase::Handshake && now >= slot.handshake_deadline)
					reject(native, slot, MBEDTLS_ERR_SSL_TIMEOUT);
		}

		void advance(Transport &native, Slot &slot, Ready state)
		{
			if(state.error)
			{
				reject(native, slot, state.native_error);
				return;
			}
			if(!matchesNeed(state, slot.handshake_need)) return;

			const int result = slot.session->handshake();
			if(result == 0) slot.phase = Phase::Ready;
			else if(const auto need = needFrom(result); need != Need::None) slot.handshake_need = need;
			else reject(native, slot, result);
		}
	};

	TlsTransport::TlsTransport(Transport &native) : native_(native)
	{
	}

	TlsTransport::~TlsTransport()
	{
		if(impl_)
		{
			if(impl_->listener.valid) std::abort();
			for(const auto &slot : impl_->slots)
				if(slot.handle.valid) std::abort();
		}
	}

	OperationResult TlsTransport::configure(const TlsServerOptions &options)
	{
		if(impl_) return {Status::InvalidState};
		if(!options.max_sessions || options.max_sessions > session_limit ||
		    !options.max_handshakes || options.max_handshakes > options.max_sessions || !options.handshake_timeout_ms)
			return {Status::InvalidArgument};

		auto candidate = std::unique_ptr<Impl>(new(std::nothrow) Impl);
		if(!candidate) return {Status::Fatal, MBEDTLS_ERR_SSL_ALLOC_FAILED};

		const auto result = loadCredentials(options.certificate, options.private_key, candidate->credentials[0]);
		if(result.status != Status::Ok) return result;

		candidate->max_sessions = options.max_sessions;
		candidate->max_handshakes = options.max_handshakes;
		candidate->handshake_timeout_ms = options.handshake_timeout_ms;
		impl_ = std::move(candidate);
		return {Status::Ok};
	}

	OperationResult TlsTransport::replaceCredentials(TlsCertificateBytes certificate,
	    TlsCertificateBytes private_key)
	{
		if(!impl_) return {Status::InvalidState};

		// Parsing also uses the TLS provider. Keep it serialized with provider
		// calls in sessions, including builds without provider-level locking.
		LockGuard<Mutex> lock(impl_->mutex);
		const auto next = 1 - impl_->current_credentials;
		if(impl_->credentials[next]) return {Status::WouldBlock};

		const auto result = loadCredentials(certificate, private_key, impl_->credentials[next]);
		if(result.status != Status::Ok) return result;

		impl_->current_credentials = next;
		impl_->releaseUnusedCredentials();
		return {Status::Ok};
	}

	ListenerResult TlsTransport::openListener(const char *address, std::uint16_t port, int backlog)
	{
		if(!impl_) return {Status::InvalidState, 0, {}, 0, {}};
		LockGuard<Mutex> lock(impl_->mutex);
		if(impl_->listener.valid) return {Status::InvalidState, 0, {}, 0, {}};

		auto result = native_.openListener(address, port, backlog);
		impl_->listener = result.handle;
		return result;
	}

	AcceptResult TlsTransport::accept(Handle listener)
	{
		if(!impl_) return {Status::InvalidState, 0, {}, {}};
		LockGuard<Mutex> lock(impl_->mutex);
		if(!sameHandle(listener, impl_->listener)) return {Status::InvalidArgument, 0, {}, {}};

		impl_->expire(native_, tcpMilliseconds());
		for(auto &slot : impl_->slots)
		{
			if(slot.phase == Phase::PendingClose)
			{
				const AcceptResult result{Status::Fatal, slot.error, slot.handle, slot.cleanup};
				slot = {};
				return result;
			}
			if(slot.phase == Phase::Ready)
			{
				slot.phase = Phase::Active;
				return {Status::Ok, 0, slot.handle, {}};
			}
		}

		auto accepted = native_.accept(listener);
		if(accepted.status != Status::Ok || !accepted.handle.valid) return accepted;

		Slot *empty = nullptr;
		std::size_t handshakes = 0;
		for(std::size_t index = 0; index < impl_->max_sessions; ++index)
		{
			auto &slot = impl_->slots[index];
			if(slot.phase == Phase::Free && !empty) empty = &slot;
			if(slot.phase == Phase::Handshake) ++handshakes;
		}

		int error = 0;
		if(empty && handshakes < impl_->max_handshakes)
		{
			empty->session.reset(new(std::nothrow) MbedTlsSession);
			const auto credentials = impl_->current_credentials;
			error = empty->session ? empty->session->begin(*impl_->credentials[credentials], native_,
			        accepted.handle) : MBEDTLS_ERR_SSL_ALLOC_FAILED;
			if(!error)
			{
				empty->credentials_index = credentials;
				empty->handle = accepted.handle;
				empty->phase = Phase::Handshake;
				empty->handshake_deadline = tcpMilliseconds() + impl_->handshake_timeout_ms;
				return {Status::WouldBlock, 0, {}, {}};
			}
			empty->session.reset();
		}

		// Before the TLS handshake no HTTP error can be sent. Native TCP
		// admission/cleanup errors retain the existing accept contract.
		const auto closed = native_.abort(accepted.handle);
		if(closed.released) return {Status::WouldBlock, 0, {}, {}};
		return {Status::Fatal, error ? error : closed.native_error, accepted.handle, closed};
	}

	int TlsTransport::listenerError(Handle listener)
	{
		return native_.listenerError(listener);
	}

	PeerAddress TlsTransport::peerAddress(Handle handle)
	{
		return native_.peerAddress(handle);
	}

	IoResult TlsTransport::readSome(Handle handle, std::uint8_t *destination, std::size_t capacity)
	{
		if(!impl_ || !destination || !capacity) return {IoStatus::InvalidArgument};
		LockGuard<Mutex> lock(impl_->mutex);
		auto *slot = impl_->find(handle);
		if(!slot || slot->phase != Phase::Active) return {IoStatus::InvalidState};
		if(slot->error) return {IoStatus::Fatal, 0, slot->error};
		if(slot->peer_closed) return {IoStatus::PeerClosed};
		if(slot->write_need != Need::None) return {IoStatus::WouldBlock};

		const int result = slot->session->read(destination, capacity);
		slot->read_need = needFrom(result);
		if(result > 0) return {IoStatus::Progress, static_cast<std::size_t>(result)};
		if(slot->read_need != Need::None) return {IoStatus::WouldBlock};
		if(result == MBEDTLS_ERR_SSL_PEER_CLOSE_NOTIFY)
		{
			slot->peer_closed = true;
			return {IoStatus::PeerClosed};
		}

		// A raw EOF is an unclean TLS close, not a valid end-of-stream.
		slot->error = result ? result : MBEDTLS_ERR_SSL_CONN_EOF;
		return {IoStatus::Fatal, 0, slot->error};
	}

	IoResult TlsTransport::writeSome(Handle handle, const std::uint8_t *bytes, std::size_t size)
	{
		if(!impl_ || !bytes || !size) return {IoStatus::InvalidArgument};
		LockGuard<Mutex> lock(impl_->mutex);
		auto *slot = impl_->find(handle);
		if(!slot || slot->phase != Phase::Active || slot->sent_notify) return {IoStatus::InvalidState};
		if(slot->error) return {IoStatus::Fatal, 0, slot->error};
		if(slot->peer_closed) return {IoStatus::PeerClosed};
		if(slot->read_need == Need::Write) return {IoStatus::WouldBlock};

		const auto address = reinterpret_cast<std::uintptr_t>(bytes);
		if(slot->write_need != Need::None && (slot->write_address != address || slot->write_size != size))
		{
			slot->error = MBEDTLS_ERR_SSL_BAD_INPUT_DATA;
			return {IoStatus::Fatal, 0, slot->error};
		}

		const int result = slot->session->write(bytes, size);
		slot->write_need = needFrom(result);
		if(result > 0) return {IoStatus::Progress, static_cast<std::size_t>(result)};
		if(slot->write_need != Need::None)
		{
			slot->write_address = address;
			slot->write_size = size;
			return {IoStatus::WouldBlock};
		}
		if(result == MBEDTLS_ERR_SSL_PEER_CLOSE_NOTIFY)
		{
			slot->peer_closed = true;
			return {IoStatus::PeerClosed};
		}
		slot->error = result ? result : MBEDTLS_ERR_SSL_INTERNAL_ERROR;
		return {IoStatus::Fatal, 0, slot->error};
	}

	WaitResult TlsTransport::wait(const Interest *interests, Ready *ready, std::size_t count,
	    std::uint32_t timeout_ms)
	{
		if(!ready) return {WaitStatus::InvalidArgument};
		std::fill_n(ready, count, Ready{});
		if(!impl_ || !interests || !count) return {WaitStatus::InvalidArgument};
		for(std::size_t index = 0; index < count; ++index)
			if(!interests[index].read && !interests[index].write) return {WaitStatus::InvalidArgument};

		// The extra slot is for the listener. A pending TLS handshake consumes
		// one session slot, so no separate poll buffer scales with backlog.
		std::array<Interest, session_limit + 1> raw{};
		std::array<Ready, session_limit + 1> results{};
		std::size_t raw_count = 0;
		bool waiting_listener = false;
		const auto find = [&](Handle handle) {
			std::size_t index = 0;
			while(index < raw_count && !sameHandle(raw[index].handle, handle)) ++index;
			return index;
		};
		const auto add = [&](Handle handle) -> Interest * {
			const auto index = find(handle);
			if(index == raw.size()) return nullptr;
			if(index == raw_count) raw[raw_count++].handle = handle;
			return &raw[index];
		};
		{
			LockGuard<Mutex> lock(impl_->mutex);
			const auto now = tcpMilliseconds();
			for(std::size_t index = 0; index < count; ++index)
			{
				const auto &requested = interests[index];
				if(sameHandle(requested.handle, impl_->listener))
				{
					auto &interest = *add(requested.handle);
					interest.read |= requested.read;
					interest.write |= requested.write;
					waiting_listener |= requested.read;
				}
				else if(auto *slot = impl_->find(requested.handle); slot && slot->phase == Phase::Active)
				{
					Interest interest{requested.handle};
					slot->addInterest(interest, requested);
					if(interest.read || interest.write)
					{
						auto &native = *add(interest.handle);
						native.read |= interest.read;
						native.write |= interest.write;
					}
					const auto buffered = slot->readyFor(requested, {});
					if(buffered.readable || slot->error) timeout_ms = 0;
				}
				else timeout_ms = 0;
			}
			if(waiting_listener)
			{
				impl_->expire(native_, now);
				if(impl_->acceptReady()) timeout_ms = 0;
				for(const auto &slot : impl_->slots)
				{
					if(slot.phase != Phase::Handshake) continue;
					addNeed(*add(slot.handle), slot.handshake_need);
					timeout_ms = static_cast<std::uint32_t>(
					    std::min<std::uint64_t>(timeout_ms, slot.handshake_deadline - now));
				}
			}
		}

		if(!raw_count && timeout_ms) sleepTcpWorker(timeout_ms);

		const auto selected = raw_count ? native_.wait(raw.data(), results.data(), raw_count, timeout_ms) :
		    WaitResult{WaitStatus::Timeout};
		if(selected.status != WaitStatus::Ready && selected.status != WaitStatus::Timeout)
			return selected;

		LockGuard<Mutex> lock(impl_->mutex);
		if(waiting_listener)
		{
			impl_->expire(native_, tcpMilliseconds());
			for(auto &slot : impl_->slots)
			{
				if(slot.phase != Phase::Handshake) continue;
				const auto index = find(slot.handle);
				if(index < raw_count) impl_->advance(native_, slot, results[index]);
			}
		}

		std::size_t ready_count = 0;
		for(std::size_t index = 0; index < count; ++index)
		{
			const auto &requested = interests[index];
			const auto native_index = find(requested.handle);
			const auto state = native_index < raw_count ? results[native_index] : Ready{};
			if(sameHandle(requested.handle, impl_->listener))
				ready[index] = {requested.read && (state.readable || impl_->acceptReady()),
				                requested.write && state.writable, state.error, state.native_error};
			else if(auto *slot = impl_->find(requested.handle); slot && slot->phase == Phase::Active)
				ready[index] = slot->error ? Ready{false, false, true, slot->error} : slot->readyFor(requested, state);
			else
				ready[index].error = true;

			if(ready[index].readable || ready[index].writable || ready[index].error) ++ready_count;
		}
		return {ready_count ? WaitStatus::Ready : WaitStatus::Timeout, ready_count};
	}

	OperationResult TlsTransport::shutdownWrite(Handle handle)
	{
		if(!impl_) return {Status::InvalidState};
		LockGuard<Mutex> lock(impl_->mutex);
		auto *slot = impl_->find(handle);
		if(!slot || slot->phase != Phase::Active) return {Status::InvalidState};
		if(slot->sent_notify) return {Status::Ok};
		if(slot->write_need != Need::None || slot->read_need == Need::Write) return {Status::WouldBlock};
		if(slot->error) return {Status::Fatal, slot->error};

		const int result = slot->session->closeNotify();
		if(!result)
		{
			slot->sent_notify = true;
			return {Status::Ok};
		}
		if(needFrom(result) != Need::None) return {Status::WouldBlock};
		slot->error = result;
		return {Status::Fatal, result};
	}

	CloseResult TlsTransport::finish(Handle &handle, bool graceful)
	{
		if(!impl_ || !handle.valid) return {Status::InvalidArgument};
		LockGuard<Mutex> lock(impl_->mutex);
		if(sameHandle(handle, impl_->listener))
		{
			// No application owns these sockets yet. Close them before
			// releasing the listener, preserving any retained native error.
			for(auto &slot : impl_->slots)
			{
				if(slot.phase == Phase::Handshake || slot.phase == Phase::Ready ||
				    (slot.phase == Phase::PendingClose && slot.cleanup.status == Status::WouldBlock))
					impl_->reject(native_, slot, 0);

				if(slot.phase == Phase::PendingClose) return slot.cleanup;
			}
			const auto closed = graceful ? native_.close(handle) : native_.abort(handle);
			if(closed.released) impl_->listener = {};
			return closed;
		}

		auto *slot = impl_->find(handle);
		if(slot)
		{
			if(slot->phase == Phase::ActiveClose && slot->cleanup.status != Status::WouldBlock)
				return slot->cleanup;

			// Best effort for a healthy stream. Close never waits for a peer
			// alert or flushes a stalled plaintext write.
			if(graceful && slot->phase == Phase::Active && !slot->error && !slot->sent_notify &&
			    slot->write_need == Need::None && slot->read_need != Need::Write)
				(void)slot->session->closeNotify();

			slot->session.reset();
			impl_->releaseUnusedCredentials();
		}
		const auto closed = graceful ? native_.close(handle) : native_.abort(handle);
		if(slot)
		{
			if(closed.released) *slot = {};
			else
			{
				slot->cleanup = closed;
				slot->phase = Phase::ActiveClose;
			}
		}
		return closed;
	}

	CloseResult TlsTransport::close(Handle &handle)
	{
		return finish(handle, true);
	}

	CloseResult TlsTransport::abort(Handle &handle)
	{
		return finish(handle, false);
	}

} // namespace NaWServer::tcp
