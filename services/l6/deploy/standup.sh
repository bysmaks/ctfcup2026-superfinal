#!/usr/bin/env bash
# Standing rig: the whole challenge chain, left running for poking.
#
#   network "challenge":  l5, l6, dummy, core (a second dummy standing in
#                         for l7 until the real one exists)
#   ctfcup-player:        the "player machine" — runs the l6 connect client
#                         (TCP 127.0.0.1:50051 forwarded to the host), has
#                         grpcurl, nc, python and forge.py
#
# from the mac:
#   grpcurl -plaintext 127.0.0.1:50051 list                    # the tunnel (TCP fwd works)
#   docker exec -it ctfcup-player nc -u l5 7777                # the desk, by hand
#   docker exec ctfcup-player python3 /solve/l5_forge.py l5 7777  # the l5 solve
#   docker exec -it ctfcup-player sh                           # full toolbox
#
# (colima only forwards TCP to the host, so UDP poking goes through the
# player container.)
set -euo pipefail

L6="$(cd "$(dirname "$0")/.." && pwd)"
ROOT="$(cd "$L6/.." && pwd)"
NET=challenge
ARCH="$(docker version --format '{{.Server.Arch}}')"

docker info >/dev/null 2>&1 || { echo "[-] docker daemon down" >&2; exit 1; }

echo "[*] images (cached after the first run)"
if ! docker image inspect ctfcup-e2e-player >/dev/null 2>&1; then
	docker build -q -t ctfcup-e2e-player - >/dev/null <<'EOF'
FROM golang:1.26-alpine
RUN go install github.com/fullstorydev/grpcurl/cmd/grpcurl@latest
ENV PATH=$PATH:/go/bin
EOF
fi
docker build -q -t ctfcup/l5    -f "$ROOT/l5/Dockerfile"  "$ROOT/l5" >/dev/null
docker build -q -t ctfcup/l6    -f "$L6/Dockerfile.l6"    "$L6"       >/dev/null
docker build -q -t ctfcup/dummy -f "$L6/Dockerfile.dummy" "$L6"       >/dev/null
docker build -q -t ctfcup-player - >/dev/null <<'EOF'
FROM ctfcup-e2e-player
RUN apk add --no-cache python3 busybox-extras
EOF

echo "[*] handout binary (linux/$ARCH, unstripped)"
mkdir -p "$L6/bin"
(cd "$L6" && CGO_ENABLED=0 GOOS=linux GOARCH="$ARCH" go build -o "$L6/bin/l6" ./cmd/l6)

docker network create "$NET" >/dev/null 2>&1 || true

echo "[*] containers"
docker rm -f l5 l6 dummy core ctfcup-player >/dev/null 2>&1 || true
docker run -d --name l5 --network "$NET" --network-alias l5 \
	-e FLAG_L5=ctfcup{layer5} ctfcup/l5 >/dev/null
docker run -d --name dummy --network "$NET" --network-alias dummy \
	-e DUMMY_NAME=dummy -e DUMMY_CORE=core:50051 ctfcup/dummy >/dev/null
docker run -d --name core --network "$NET" --network-alias core \
	-e DUMMY_NAME=core -e DUMMY_CORE=core:50051 ctfcup/dummy >/dev/null
docker run -d --name l6 --network "$NET" --network-alias l6 \
	-e L6_BACKEND=dummy:50051 -e L6_DESK=l5:7777 ctfcup/l6 >/dev/null
docker run -d --name ctfcup-player --network "$NET" \
	-p 127.0.0.1:50051:50051 \
	-v "$L6/bin:/ctf:ro" -v "$ROOT/../solver:/solve:ro" \
	ctfcup-player sh -c "/ctf/l6 connect l6:7778 --listen 0.0.0.0:50051 & sleep infinity" >/dev/null
sleep 1

echo "[*] sanity: the desk answers, the tunnel answers"
docker exec ctfcup-player sh -c "printf 'STATUS\n' | nc -u -w 1 l5 7777" | head -1
docker exec ctfcup-player grpcurl -plaintext 127.0.0.1:50051 list 2>&1 | head -1 || true

echo
echo "[+] rig is up. poking:"
echo "    docker exec -it ctfcup-player nc -u l5 7777                 # desk: HELP, AUTH alice, ..."
echo "    docker exec ctfcup-player python3 /solve/l5_forge.py l5 7777   # l5 solve (prints both tickets)"
echo "    grpcurl -plaintext 127.0.0.1:50051 list                     # tunnel: ticket required"
echo "    grpcurl -plaintext -H 'x-ticket: <t>' 127.0.0.1:50051 list   # reflection through the tunnel"
echo "    grpcurl -plaintext -H 'x-ticket: <staff>' -H 'dst: core:50051' \\"
echo "      -d '{}' 127.0.0.1:50051 dummy.Info/Info                    # THE EXPLOIT"
echo "    docker exec -it ctfcup-player sh                             # toolbox (grpcurl, nc, python)"
echo "    teardown: docker rm -f l5 l6 dummy core ctfcup-player"
