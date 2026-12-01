"""Read-only Delta X cell monitor. Copy the key from Setup > Socket."""
import argparse
import json
import os
from deltax_socket import DeltaXSocket


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--host", default="127.0.0.1")
    parser.add_argument("--port", type=int, default=8844)
    args = parser.parse_args()
    key = os.environ.get("DELTAX_SOCKET_KEY")
    if not key:
        parser.error("Set DELTAX_SOCKET_KEY to the desktop Socket access key")
    with DeltaXSocket(args.host, args.port, key) as cell:
        print(json.dumps(cell.call("cell.state"), indent=2))
        cell.call("events.subscribe", {"topics": ["state", "device", "vision"]})
        while True:
            print(json.dumps(cell.next_event(), ensure_ascii=False))


if __name__ == "__main__":
    try:
        main()
    except KeyboardInterrupt:
        pass
