FROM ubuntu:24.04 AS build
ENV DEBIAN_FRONTEND=noninteractive
RUN apt-get update && apt-get install -y --no-install-recommends \
        build-essential cmake pkg-config \
        libgrpc++-dev libgrpc-dev libprotobuf-dev \
        protobuf-compiler protobuf-compiler-grpc \
    && rm -rf /var/lib/apt/lists/*
COPY server /src/server
COPY proto /src/proto
RUN cmake -S /src/server -B /build -DCMAKE_BUILD_TYPE=Debug \
    && cmake --build /build -j"$(nproc)" \
    && mkdir -p /runtime-libs \
    && ldd /build/controllerd \
        | awk '/=> \//{print $3}' | sort -u \
        | xargs -I{} cp -L {} /runtime-libs/

FROM ubuntu:24.04
ENV DEBIAN_FRONTEND=noninteractive \
    CTRL_LISTEN=0.0.0.0:50051 \
    CTRL_ARM_ADDR=armd-sim:9000 \
    LD_LIBRARY_PATH=/runtime-libs
RUN apt-get update && apt-get install -y --no-install-recommends ca-certificates python3 \
    && rm -rf /var/lib/apt/lists/*
COPY --from=build /build/controllerd /usr/local/bin/controllerd
COPY --from=build /runtime-libs /runtime-libs
COPY www /srv/www
COPY entrypoint.sh /entrypoint.sh
RUN chmod +x /entrypoint.sh
EXPOSE 50051
ENTRYPOINT ["/entrypoint.sh"]
