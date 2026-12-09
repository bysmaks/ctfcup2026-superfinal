#!/usr/bin/env python3
"""L4: сессия на UDP 4001 с того же source port, что и диагностика.

    python3 l4_hello.py --controller fd4d:6f76:1:2::20 --sport 40000

Фильтр держит запись «протокол, адрес, порт источника» 60 секунд после запроса
к диагностике (порт 4000) и, пока запись жива, пропускает с этого порта любой
другой порт. HELLO на 4001 с того же source port возвращает флаг L4 и адреса
стола L5 и моста L6.
"""

import common


def main() -> int:
    args = common.player_parser(__doc__.splitlines()[0]).parse_args()
    result = common.hello(args.controller, args.sport)
    for entry in result.get("upstream", []):
        common.out("L4", f"{entry['svc']} на [{entry['addr']}]:{entry['port']}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
