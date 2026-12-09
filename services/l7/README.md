# L7 — контроллер манипулятора

gRPC-контроллер робо-руки (уровень 7 финала кубка). Участники добираются сюда через L6 (UDP→gRPC конвертер). Цель — провести рукой так, чтобы она физически нажала кнопку на сцене.

## Состав

- `Dockerfile`, `server/`, `proto/`, `www/`, `entrypoint.sh` — образ `ctfcup/controller` (контейнер `controller`, алиасы `core` и `l7`).
- `proto/controller/v1/controller.proto` — единственный файл, который выдаётся игрокам (копия — `public/l7/controller.proto`).
- `proto/controller/v1/maintenance.proto` — скрытый сервис `controller.v1.maint.MaintenanceApi`, находится через server reflection.
- `www/archive/fw/` — части прошивки контроллера для SSRF через `LoadJobCard`.
- Решение: `solver/l7_overflow.py` (референс), полная цепочка — `solver/player_run.py`, e2e — `solver/e2e-l7.sh`.

## Контракт для L6

- gRPC-цель: `core:50051` (алиас контейнера `controller`), plaintext без TLS.
- Контроллер говорит с платой через USB-serial (`CTRL_ARM_ADDR`, `CTRL_SERIAL_BAUD=115200`).
- Порт 50051 наружу не публикуется; файловый сервер контроллера слушает 127.0.0.1:8000 внутри контейнера.
- Файловый сервер и последовательный порт платы участникам напрямую недоступны.
