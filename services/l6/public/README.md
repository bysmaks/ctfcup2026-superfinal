# l6/public/ — player handouts

Everything the challengers receive from this layer.

- The client binary is `public/l6/l6` (amd64), built by `Dockerfile.l6`; the
  same binary also runs in proxy mode. `services/l6/deploy/standup.sh` builds a
  local copy into `services/l6/bin/`.
- The module sources without comments and tests are in `public/l6/src/`.
- `l6 connect <proxy-udp-addr> --ticket <t> --listen 127.0.0.1:50051
  [--sport <port>]` presents a local gRPC endpoint; `--sport` sends every call
  from one source port chosen by the player (0: one port for this process).
- The binary is unstripped: the proxy mode and the internal frame codec are
  meant to be reversed.
- The core proto is the L7 handout (`public/l7/controller.proto`), not ours.
