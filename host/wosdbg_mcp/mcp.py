"""MCP over stdio: newline-delimited JSON-RPC 2.0, tools only."""

import json
import sys

from . import __version__
from .tools import ERRORS, INSTRUCTIONS, SPECS, Tools

PROTOCOL = "2025-06-18"


def call(tools, name, arguments):
    """(result object, is_error)"""
    if name not in SPECS:
        return {"error": f"unknown tool {name}"}, True
    try:
        return getattr(tools, name)(**(arguments or {})), False
    except TypeError as error:
        return {"error": f"bad arguments for {name}: {error}"}, True
    except ERRORS as error:
        return {"error": str(error)}, True


def _handle(tools, message):
    method = message.get("method")
    params = message.get("params") or {}
    if method == "initialize":
        return {
            "protocolVersion": params.get("protocolVersion") or PROTOCOL,
            "capabilities": {"tools": {}},
            "serverInfo": {"name": "wosdbg-mcp", "version": __version__},
            "instructions": INSTRUCTIONS,
        }
    if method == "ping":
        return {}
    if method == "tools/list":
        return {"tools": [{"name": name, "description": spec["description"], "inputSchema": spec["schema"]}
                          for name, spec in SPECS.items()]}
    if method == "tools/call":
        result, is_error = call(tools, params.get("name"), params.get("arguments"))
        return {"content": [{"type": "text", "text": json.dumps(result, indent=1)}], "isError": is_error}
    raise LookupError(method)


def serve(stdin=sys.stdin, stdout=sys.stdout):
    tools = Tools()
    try:
        for line in stdin:
            line = line.strip()
            if not line:
                continue
            try:
                message = json.loads(line)
            except ValueError:
                continue
            if "id" not in message:
                continue  # a notification
            try:
                reply = {"jsonrpc": "2.0", "id": message["id"], "result": _handle(tools, message)}
            except LookupError:
                reply = {"jsonrpc": "2.0", "id": message["id"],
                         "error": {"code": -32601, "message": f"method not found: {message.get('method')}"}}
            except Exception as error:  # never die on one request
                reply = {"jsonrpc": "2.0", "id": message["id"], "error": {"code": -32603, "message": str(error)}}
            stdout.write(json.dumps(reply) + "\n")
            stdout.flush()
    finally:
        tools.close()
