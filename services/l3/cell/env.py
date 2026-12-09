"""Загрузка .env"""
import os

_HERE = os.path.dirname(__file__)
_DEFAULT_PATHS = (
    ".env",
    os.path.join(_HERE, "..", "deploy", ".env"),             # services/l3/deploy/.env
    os.path.join(_HERE, "..", "..", "l4", "deploy", ".env"),  # services/l4/deploy/.env (перекрывает)
    "../.env",
    "../../.env",
)


def load_env(paths: tuple[str, ...] = _DEFAULT_PATHS) -> dict:
    loaded = {}
    for path in paths:
        if not os.path.isfile(path):
            continue
        with open(path) as f:
            for line in f:
                line = line.strip()
                if not line or line.startswith("#") or "=" not in line:
                    continue
                key, _, value = line.partition("=")
                loaded[key.strip()] = value.strip().strip('"').strip("'")
    # env имеет приоритет
    loaded.update({k: v for k, v in os.environ.items() if k in loaded})
    return loaded


def get(loaded: dict, key: str, default: str | None = None) -> str | None:
    return loaded.get(key, os.environ.get(key, default))
