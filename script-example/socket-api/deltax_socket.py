"""DXS1 synchronous client. Standard library only; never replays on reconnect."""
import collections
import json
import socket
import time


class SocketError(RuntimeError):
    def __init__(self, code, message):
        super().__init__(f"{code}: {message}")
        self.code = code


class DeltaXSocket:
    MAX_MESSAGE = 1024 * 1024

    def __init__(self, host, port, token, timeout=130):
        self._socket = socket.create_connection((host, port), timeout=timeout)
        self._socket.settimeout(timeout)
        self._buffer = bytearray()
        self._sequence = 0
        self.events = collections.deque(maxlen=1000)
        try:
            if self._line() != b"deltax":
                raise SocketError("protocol", "Unexpected server greeting")
            self.call("auth", {"token": token})
        except BaseException:
            self.close()
            raise

    def _fill(self):
        data = self._socket.recv(65536)
        if not data:
            raise SocketError("disconnected", "Check cell state before retrying control actions")
        self._buffer.extend(data)
        if len(self._buffer) > self.MAX_MESSAGE + 65568:
            raise SocketError("protocol", "Input buffer exceeded the limit")

    def _line(self):
        while b"\n" not in self._buffer:
            if len(self._buffer) > 32:
                raise SocketError("protocol", "Invalid frame header")
            self._fill()
        end = self._buffer.index(b"\n")
        line = bytes(self._buffer[:end])
        del self._buffer[:end + 1]
        return line

    def _receive(self):
        header = self._line()
        if not header.startswith(b"DXS1 "):
            raise SocketError("protocol", "Expected DXS1")
        try:
            size = int(header[5:])
        except ValueError as exc:
            raise SocketError("protocol", "Invalid frame size") from exc
        if not 2 <= size <= self.MAX_MESSAGE:
            raise SocketError("protocol", "Invalid frame size")
        while len(self._buffer) < size:
            self._fill()
        payload = bytes(self._buffer[:size])
        del self._buffer[:size]
        message = json.loads(payload.decode("utf-8"))
        if not isinstance(message, dict):
            raise SocketError("protocol", "Expected a JSON object")
        return message

    def call(self, method, params=None):
        """One outstanding request; use a separate client per independent worker."""
        self._sequence += 1
        request_id = str(self._sequence)
        payload = json.dumps({"id": request_id, "method": method, "params": params or {}},
                             ensure_ascii=False, separators=(",", ":"), allow_nan=False).encode("utf-8")
        if len(payload) > self.MAX_MESSAGE:
            raise ValueError("Request exceeds 1 MiB")
        self._socket.sendall(b"DXS1 " + str(len(payload)).encode("ascii") + b"\n" + payload)
        deadline = time.monotonic() + self._socket.gettimeout()
        while True:
            if time.monotonic() > deadline:
                raise SocketError("timeout", "Check state before sending a new action")
            message = self._receive()
            if "event" in message:
                self.events.append(message)
                continue
            if message.get("id") != request_id:
                raise SocketError("protocol", "Unexpected response ID")
            if not message.get("ok"):
                error = message.get("error", {})
                raise SocketError(error.get("code", "unknown"), error.get("message", "Request failed"))
            return message.get("result", {})

    def next_event(self):
        """Receive a subscribed event; do not call concurrently with call()."""
        if self.events:
            return self.events.popleft()
        message = self._receive()
        if "event" not in message:
            raise SocketError("protocol", "Expected an event")
        return message

    def close(self):
        self._socket.close()

    def __enter__(self):
        return self

    def __exit__(self, *_):
        self.close()
