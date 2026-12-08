// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Oleg Kozhevnikov
#include <NaWServer/mcp.h>
#include <cstring>
#include <iostream>
#include <string>
using namespace NaWServer;
namespace
{
	mcp::ToolResult text(void *, const json::Document &, json::Value, json::Writer &w)
	{
		return w.string("plain UTF-8 text") ? mcp::ToolResult::Success : mcp::ToolResult::Failed;
	}

	mcp::ToolResult image(void *, const json::Document &, json::Value, json::Writer &w)
	{
		return w.string("aGVsbG8=") ? mcp::ToolResult::Success : mcp::ToolResult::Failed;
	}

	mcp::ToolResult raw(void *context, const json::Document &, json::Value, json::Writer &w, bool &is_error)
	{
		is_error = true;
		w.append(static_cast<const char *>(context));
		return mcp::ToolResult::Success;
	}

	mcp::ToolResult oversized(void *, const json::Document &, json::Value, json::Writer &w)
	{
		return w.string(std::string(10000, 'x')) ? mcp::ToolResult::Success : mcp::ToolResult::Failed;
	}

}
int main()
{
	alignas(std::max_align_t) unsigned char reader[NAWSERVER_JSON_WORKSPACE_BYTES];
	char output[NAWSERVER_MCP_OUTPUT_BYTES];
	mcp::Workspace workspace{reader, sizeof(reader), output, sizeof(output)};
	const mcp::Tool tools[]{{"text", "text", R"({"type":"object"})", text},
		{"image", "image", R"({"type":"object"})", image, nullptr, true, "image/png"},
		{"oversized", "oversized", R"({"type":"object"})", oversized, nullptr, true, "image/png"}};
	mcp::Endpoint endpoint(tools, 3, workspace);
	for(const auto *name:{"text", "image", "oversized"})
	{
		const std::string request = std::string(R"({"jsonrpc":"2.0","id":1,"method":"tools/call","params":{"name":")") +
		    name + R"(","arguments":{}}})";
		auto reply = endpoint.dispatch(request); if(reply.status != 200)
		{
			std::cerr << name << " status " << reply.status; return 1;
		}

		json::Document parsed(reader, sizeof(reader)); if(parsed.parse(reply.body) != json::Error::None) return 2;

		const auto result = parsed.member(parsed.root(), "result"),
		    first = parsed.element(parsed.member(result, "content"), 0);
		if(std::strcmp(name, "image") == 0)
		{
			if(!parsed.equals(parsed.member(first, "type"), "image") || !parsed.equals(parsed.member(first, "mimeType"),
			    "image/png") || !parsed.equals(parsed.member(first, "data"), "aGVsbG8="))
				return 3;
		}
		else if(std::strcmp(name, "text") == 0)
		{
			if(!parsed.equals(parsed.member(first, "type"), "text") || !parsed.equals(parsed.member(first, "text"),
			    "plain UTF-8 text"))
				return 4;
		}
		else
		{
			bool failed = false;
			if(!parsed.boolean(parsed.member(result, "isError"), failed) || !failed || parsed.member(first, "data"))
				return 5;
		}
	}
	char array[] = R"([{"type":"text","text":"message"}])", scalar[] = "123", invalid[] = "[";
	std::string overflow(2 * sizeof(output), 'x');
	for (char *value : {array, scalar, invalid, overflow.data()})
	{
		const mcp::Tool tool{"raw", "raw", "{}", text, value, true, nullptr, raw};
		mcp::Endpoint raw_endpoint(&tool, 1, workspace);
		const auto reply = raw_endpoint.dispatch(R"({"jsonrpc":"2.0","id":1,"method":"tools/call","params":{"name":"raw"}})");
		if (value != array)
		{
			if (reply.status != 500) return 6;
			continue;
		}
		json::Document parsed(reader, sizeof(reader));
		if (reply.status != 200 || parsed.parse(reply.body) != json::Error::None) return 7;
		const auto result = parsed.member(parsed.root(), "result");
		const auto first = parsed.element(parsed.member(result, "content"), 0);
		bool is_error = false;
		if (!parsed.boolean(parsed.member(result, "isError"), is_error) || !is_error ||
		    !parsed.equals(parsed.member(first, "text"), "message")) return 8;
	}
	std::cout << "PASS: legacy text, typed image and bounded overflow error\n";
}
