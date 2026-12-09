"""Общий JSON-RPC слой стенда: rid-идемпотентность, лимиты."""
import hashlib
import json
import time
from collections import OrderedDict

RPC_MAX_DATAGRAM = 900
RID_TTL_SEC = 120
RID_LRU_MAX = 64


class RPCError(Exception):
    def __init__(self, code: str):
        super().__init__(code)
        self.code = code


class RPCServer:
    """Идемпотентность по rid: повтор тех же байт -> сохранённый ответ,
    тот же rid с другим телом -> REQUEST_CONFLICT."""

    def __init__(self):
        self._cache: OrderedDict[int, tuple[str, bytes]] = OrderedDict()

    def handle(self, request_bytes: bytes, handler) -> bytes:
        if len(request_bytes) > RPC_MAX_DATAGRAM:
            return self._error(None, "REQUEST_TOO_LARGE")
        try:
            req = json.loads(request_bytes.decode("utf-8"))
            rid = int(req["rid"])
            op = str(req["op"])
            args = req.get("args", {}) or {}
        except (ValueError, KeyError, UnicodeDecodeError):
            return self._error(None, "MALFORMED_REQUEST")

        body_hash = hashlib.sha256(request_bytes).hexdigest()
        cached = self._cache.get(rid)
        if cached is not None:
            stored_hash, response = cached
            if stored_hash == body_hash:
                self._cache.move_to_end(rid)
                return response
            return self._error(rid, "REQUEST_CONFLICT")

        result = handler(op, args)  # может кинуть RPCError
        resp = json.dumps({"rid": rid, "ok": True, "result": result},
                          separators=(",", ":")).encode()
        self._cache[rid] = (body_hash, resp)
        self._cache.move_to_end(rid)
        while len(self._cache) > RID_LRU_MAX:
            self._cache.popitem(last=False)
        return resp

    @staticmethod
    def _error(rid, code: str) -> bytes:
        return json.dumps({"rid": rid, "ok": False, "error": code},
                          separators=(",", ":")).encode()


def evict_expired(cache: dict, now: float) -> None:
    for key in [k for k, v in cache.items() if v < now]:
        del cache[key]
