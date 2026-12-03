"""python3 -m wosdbg_mcp            the MCP server on stdio
python3 -m wosdbg_mcp tools         list the tools
python3 -m wosdbg_mcp call TOOL ['{"json": "arguments"}']   one call (no session is kept)
"""

import json
import sys

from . import mcp
from .tools import SPECS, Tools


def main(argv):
    if not argv:
        mcp.serve()
        return 0
    if argv[0] == "tools":
        for name, spec in SPECS.items():
            print(f"{name}: {spec['description']}")
        return 0
    if argv[0] == "call" and len(argv) >= 2:
        tools = Tools()
        try:
            result, is_error = mcp.call(tools, argv[1], json.loads(argv[2]) if len(argv) > 2 else {})
        finally:
            tools.close()
        print(json.dumps(result, indent=1))
        return 1 if is_error else 0
    print(__doc__)
    return 2


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
