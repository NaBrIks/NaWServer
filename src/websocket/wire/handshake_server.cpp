// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Oleg Kozhevnikov

#include "handshake.h"
#include "http/wire/request_parser.h"

namespace NaWServer::websocket::wire
{

	int validateHandshake(const http::wire::RequestParser &request)
	{
		if(request.head().method != HttpMethod::Get || !request.http11() || request.head().content_length != 0)
			return 400;

		for(const char *name : {"Upgrade", "Connection", "Sec-WebSocket-Version", "Sec-WebSocket-Key"})
			if(request.headerCount(name) != 1)
				return 400;

		return hasHeaderToken(*request.headerValue("Upgrade"), "websocket") &&
		       hasHeaderToken(*request.headerValue("Connection"), "upgrade") &&
		       *request.headerValue("Sec-WebSocket-Version") == "13" &&
		       validWebSocketKey(*request.headerValue("Sec-WebSocket-Key")) ? 0 : 400;
	}

} // namespace NaWServer::websocket::wire
