#!/usr/bin/env python3
"""Boot Colossus in VICE and dump the 64K memory of it waiting for input. VICE needs an MCP server,
x64sc -mcpserver -mcpserverport 6510 (--vice-url).

    dump_colossus_runtime.py --d64 COLOSSUS.D64                     ready.ram.bin, from the disk image
    dump_colossus_runtime.py --bank cpu --tag ready_cpu --no-boot   ready_cpu.ram.bin, then, as the CPU sees it
"""

from __future__ import annotations

import argparse
import json
import sys
import time
import urllib.error
import urllib.request
from pathlib import Path
from typing import Any

sys.path.insert(0, str(Path(__file__).resolve().parent))

from vice_colossus import decode_screen_bytes  # noqa: E402

OUTPUT_DIR = Path(__file__).resolve().parents[2] / "build" / "colossus_extract" / "runtime"
WARP_SPEED = 10000


def parse_args() -> argparse.Namespace:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--vice-url", default="http://localhost:6510/mcp")
    parser.add_argument("--d64", type=Path, help="disk image of Colossus Chess 4; needed but with --no-boot")
    parser.add_argument("--program", default="COLOSSUS 4.0-D",
                        help='its name on the disk, on some "COLOSSUS 4.0 (D)"; default: %(default)s')
    parser.add_argument("--tag", default="ready", help="name of the file, TAG.ram.bin")
    parser.add_argument("--no-boot", action="store_true", help="dump what VICE runs now")
    parser.add_argument("--boot-timeout-seconds", type=float, default=120.0)
    parser.add_argument("--bank", default="ram", help="memory bank of VICE to dump")
    args = parser.parse_args()
    if not args.no_boot and not (args.d64 and args.d64.is_file()):
        parser.error("--d64 must name the disk image, unless --no-boot is given")
    args.d64 = args.d64 and args.d64.resolve()      # VICE has a directory of its own
    return args


class ViceMCPClient:
    def __init__(self, url: str) -> None:
        self.url = url
        self.next_id = 1

    def call(self, tool: str, arguments: dict[str, Any] | None = None) -> Any:
        payload = {
            "jsonrpc": "2.0",
            "id": self.next_id,
            "method": "tools/call",
            "params": {"name": tool, "arguments": arguments or {}},
        }
        self.next_id += 1
        request = urllib.request.Request(
            self.url,
            data=json.dumps(payload).encode("utf-8"),
            headers={"Content-Type": "application/json"},
            method="POST",
        )
        try:
            with urllib.request.urlopen(request, timeout=30) as response:
                body = json.loads(response.read().decode("utf-8"))
        except urllib.error.URLError as exc:
            raise RuntimeError(f"could not reach VICE MCP at {self.url}: {exc}") from exc

        if body.get("error"):
            raise RuntimeError(f"{tool} failed: {body['error']}")

        content = body.get("result", {}).get("content", [])
        if content and content[0].get("type") == "text":
            text = content[0].get("text", "")
            try:
                return json.loads(text)
            except json.JSONDecodeError:
                return text
        return body.get("result")

    def read(self, address: int, size: int, **bank: str) -> bytes:
        data = self.call("vice.memory.read", {"address": f"${address:04x}", "size": size, **bank}).get("data", [])
        values = bytes((int(v, 16) if isinstance(v, str) else int(v)) & 0xFF for v in data)
        if len(values) != size:
            raise RuntimeError(f"memory read at ${address:04x} returned {len(values)} bytes, expected {size}")
        return values


def set_warp(vice: ViceMCPClient) -> None:
    vice.call("vice.machine.config.set", {"resources": {"WarpMode": 1, "Speed": WARP_SPEED}})
    vice.call("vice.execution.run")


def boot_colossus(vice: ViceMCPClient, args: argparse.Namespace) -> None:
    """Returns when the board is shown."""
    vice.call("vice.disk.attach", {"unit": 8, "path": str(args.d64)})
    vice.call("vice.machine.reset", {"mode": "hard", "run_after": True})
    vice.call("vice.autostart", {"path": str(args.d64), "program": args.program, "run": True})
    deadline = time.monotonic() + args.boot_timeout_seconds
    screen = ""
    while time.monotonic() < deadline:
        set_warp(vice)
        screen = decode_screen_bytes(list(vice.read(0x0400, 1000)))
        time.sleep(1)               # with the board shown, for it to wait for input: in warp that is long
        if "OPPONENT" in screen.upper() and "00:00:00" in screen:       # title and LOAD name it too
            return
    raise TimeoutError(f"Colossus did not reach the board within {args.boot_timeout_seconds:.1f}s\n{screen}")


def main() -> None:
    args = parse_args()
    vice = ViceMCPClient(args.vice_url)
    vice.call("vice.ping")
    if args.no_boot:
        set_warp(vice)
    else:
        boot_colossus(vice, args)
    memory = b"".join(vice.read(address, 0x1000, bank=args.bank) for address in range(0, 0x10000, 0x1000))

    OUTPUT_DIR.mkdir(parents=True, exist_ok=True)
    path = OUTPUT_DIR / f"{args.tag}.ram.bin"
    path.write_bytes(memory)
    print(f"wrote {path} ({len(memory)} bytes)")


if __name__ == "__main__":
    main()
