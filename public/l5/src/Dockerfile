FROM golang:1.26 AS build
ARG TARGETARCH
WORKDIR /src
COPY go.mod go.sum ./
RUN go mod download
COPY . .
RUN CGO_ENABLED=0 GOOS=linux GOARCH=${TARGETARCH} go build -o /out/l5 ./cmd/l5

FROM scratch
COPY --from=build /out/l5 /l5
ENTRYPOINT ["/l5"]
