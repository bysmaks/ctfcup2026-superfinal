#!/usr/bin/env python3
"""L3: паспорт контроллера по IPv6.

    python3 l3_identify.py [--controller fd4d:6f76:1:2::20] [--sport 40000]

IPv4 к контроллеру закрыт. Диагностика на UDP 4000 отвечает по адресу из
адресного блока обслуживания: узел 0x20, адрес есть в карточке ячейки. IDENTIFY
возвращает паспорт контроллера с флагом L3.
"""

import common


def main() -> int:
    args = common.player_parser(__doc__.splitlines()[0]).parse_args()
    controller = common.identify(args.controller, args.sport)["controller"]
    common.out("L3", f"паспорт контроллера {controller['model']}")
    for name, service in controller["services"].items():
        common.out("L3", f"{name}: {service['proto']} {service['port']}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
