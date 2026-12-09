#!/usr/bin/env python3
"""L6: вызов до контроллера руки и флаг L6.

    python3 l6_flag.py --controller fd4d:6f76:1:2::20 --sport 40000 [--ticket <билет>]

Клиент `l6 connect --sport` открывает у участника обычный gRPC-адрес, каждый
вызов идёт в мост своей UDP-сессией. К контроллеру мост пускает только сервисный
билет, а адрес вызова задаёт заголовок dst: с dst=core:50051 вызов доходит до
контроллера, и мост кладёт флаг L6 в заголовок ответа x-l6-flag. Без --ticket
билет получает решение L5 (l5_forge.py).
"""

from pathlib import Path

import common


def main() -> int:
    parser = common.player_parser(__doc__.splitlines()[0])
    parser.add_argument("--ticket", help="сервисный билет; по умолчанию решение L5")
    parser.add_argument("--l6", type=Path, default=common.L6_CLIENT, help="клиент моста")
    args = parser.parse_args()
    desk, bridge = common.desk_and_bridge(args.controller, args.sport)
    ticket = args.ticket or common.staff_ticket(desk, args.sport)[0]
    stubs = common.protoc_stubs()
    tunnels, channel = common.tunnel(args, bridge, ticket, common.LISTEN_L6)
    try:
        flag, _pose = common.core_flag_and_pose(stubs, channel)
        if not common.is_flag(flag):
            raise RuntimeError(f"L6 flag not served: {flag!r}")
        common.out("L6", f"flag: {flag}")
    finally:
        channel.close()
        tunnels.close_all()
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
