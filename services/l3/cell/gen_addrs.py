"""Генерация адресации экземпляра команды по team_id."""
import ipaddress


def gen_addrs(team_id: int) -> dict:
    t6 = f"{team_id:x}"
    return {
        "team_id": team_id,
        "radio": {
            "v4_net": str(ipaddress.ip_network(f"10.77.{team_id}.0/30")),
            "v4_gateway": str(ipaddress.ip_interface(f"10.77.{team_id}.1/30").ip),
            "v4_pc": str(ipaddress.ip_interface(f"10.77.{team_id}.2/30").ip),
            "v6_prefix": str(ipaddress.IPv6Network(f"fd4d:6f76:{t6}:1::/64")),
            "v6_gateway": f"fd4d:6f76:{t6}:1::1",
            "v6_pc": f"fd4d:6f76:{t6}:1::2",
            "router_linklocal": "fe80::1",
        },
        "controller": {
            "v4": str(ipaddress.ip_interface(f"10.88.{team_id}.20/24").ip),
            "v6": f"fd4d:6f76:{t6}:2::20",
            "v6_prefix": str(ipaddress.IPv6Network(f"fd4d:6f76:{t6}:2::/64")),
            "private_v4": f"10.99.{team_id}.20",
            "aliases": {
                "l5": f"fd4d:6f76:{t6}:2::a5",   # session-desk
                "l6": f"fd4d:6f76:{t6}:2::a6",   # grpc-bridge
            },
        },
        "ports": {"diagnostics": 4000, "sessions": 4001},
        "upstream_ports": {"l5": 7777, "l6": 7778},
    }


def canonical_v6_ctrl(team_id: int) -> str:
    """Каноническая форма адреса контроллера: 200 -> fd4d:6f76:c8:2::20."""
    return f"fd4d:6f76:{team_id:x}:2::20"


if __name__ == "__main__":
    import json
    import sys

    print(json.dumps(gen_addrs(int(sys.argv[1])), indent=2))
