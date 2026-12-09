# X Кубок CTF России 2026 — Супер-финал

Стенд цепочки уровней на Orange Pi 5B: радио-канал → сетевые уровни → управление робо-рукой BCN3D Moveo.

## Уровни

- **L1/L2** — радиоканал (nRF24L01+, RP2040/Pico): XOR-драйвер, фрагментация и сборка IP-туннеля, turn-схема. Плюс Linux-сторона L2: TUN-мост между радио и сетью ячейки.
- **L3** — cell-router (`services/l3/`): IPv4 к контроллеру закрыт, открыт IPv6-путь обслуживания; флаг — `IDENTIFY` на UDP 4000.
- **L4** — flow-gate (`services/l4/`): фильтр с ошибкой в ключе таблицы состояний — запись держится по source port. Флаг — `HELLO` на 4001 после прогрева порта диагностикой.
- **L5** — сессионный стол (`services/l5/`, UDP 7777): выдача тикетов, kid SQLi → staff-тикет. Решение: `solver/l5_forge.py`.
- **L6** — мост UDP↔gRPC (`services/l6/`, UDP 7778): туннель с гейтом по тикету, заголовок `dst` → ретаргет на ядро. Флаг — в заголовке ответа `x-l6-flag`. Решение: `solver/l6_flag.py`.
- **L7** — контроллер манипулятора (`services/l7/`, C++): reflection → скрытый MaintenanceApi → SSRF → прошивка → переполнение стека в `SetJobAnnotation`. Решение: `solver/l7_overflow.py`, вся цепочка — `solver/player_run.py`.

## Структура

```
├── services/   # источники стенда L1–L7
│   ├── l1/     # прошивка L1 (Pico + nRF24)
│   ├── l2/     # прошивка L2 и Linux-мост
│   ├── l3/     # cell-router (Python)
│   ├── l4/     # flow-gate (C)
│   ├── l5/     # сессионный стол (Go)
│   ├── l6/     # мост UDP↔gRPC (Go)
│   └── l7/     # контроллер манипулятора (C++)
├── public/     # раздатка игрокам: исходники без комментариев, бинари, справки
├── sim/        # armd-sim: локальная замена платы руки для проверки L7
└── solver/     # референс-решения L3–L7 и e2e
```

Конфигурация стенда — `services/*/deploy/.env` (в git не коммитится); шаблоны — `.env.example` рядом.

## Проверка

```bash
(cd services/l5 && go test ./...)
(cd services/l6 && go test -race ./...)
uv run --with pytest pytest services/l2/tests -q
uv run --with pytest --with pytest-timeout pytest services/l3/tests services/l4/tests -q
uvx ruff check solver sim
```

E2E на docker (Linux, нужны `objcopy`/`sha256sum`):

```bash
solver/e2e-l6.sh
solver/e2e-l7.sh
```

Путь игрока по живому стенду — `solver/player_run.py --controller <IPv6> --sport <port>`.
