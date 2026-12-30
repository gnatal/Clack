# syntax=docker/dockerfile:1
#
# clack_server container image (Part 13).
#
#   docker build -f deploy/Dockerfile -t clack-server .
#
# Build context is the repository root. The builder compiles only the server
# (CLACK_SERVER_ONLY, no SDL) and runs its unit tests; the runtime stage holds
# the binary, its shared libraries and the backup script, and runs as a non-root
# user with all state under /var/lib/clack.

ARG ALPINE_VERSION=3.21

# ---------------------------------------------------------------------------
# Builder
# ---------------------------------------------------------------------------
FROM alpine:${ALPINE_VERSION} AS build

RUN apk add --no-cache \
        build-base cmake samurai pkgconf \
        sqlite-dev libsodium-dev openssl-dev libpng-dev libxml2-dev

WORKDIR /src
COPY . .

RUN cmake --preset linux-server -G Ninja \
 && cmake --build build/linux-server -j \
 && ctest --test-dir build/linux-server --output-on-failure \
 && install -Dm755 build/linux-server/clack_server /out/clack_server \
 && install -Dm755 deploy/clack-backup.sh /out/clack-backup

# ---------------------------------------------------------------------------
# Runtime
# ---------------------------------------------------------------------------
FROM alpine:${ALPINE_VERSION}

RUN apk add --no-cache \
        sqlite-libs libsodium libssl3 libcrypto3 libpng libxml2 \
 && addgroup -S -g 10001 clack \
 && adduser -S -D -H -u 10001 -G clack -s /sbin/nologin clack \
 && install -d -o clack -g clack -m 0700 /var/lib/clack /var/lib/clack-backups

COPY --from=build /out/clack_server /out/clack-backup /usr/local/bin/

# Secure defaults; override with -e / compose. Registration is invite-only:
# the first start prints a one-time bootstrap invite to the container log
# (docker logs clack-server). The admin listener stays on the container's
# loopback, which is all the HEALTHCHECK needs.
ENV CLACK_REGISTRATION=invite_only \
    CLACK_BIND=:: \
    CLACK_PORT=7200 \
    CLACK_ADMIN_ENABLED=true \
    CLACK_ADMIN_BIND=127.0.0.1 \
    CLACK_ADMIN_PORT=9200 \
    CLACK_DB=/var/lib/clack/clack-server.db \
    CLACK_BLOB_DIR=/var/lib/clack/blobs \
    CLACK_SEGMENT_DIR=/var/lib/clack/segments

USER clack:clack
WORKDIR /var/lib/clack
VOLUME ["/var/lib/clack"]

# 7200/tcp: chat (TLS 1.3 when a certificate is configured).
# 7200/udp: call relay.
EXPOSE 7200/tcp 7200/udp

HEALTHCHECK --interval=30s --timeout=5s --start-period=15s --retries=3 \
    CMD wget -q -T 4 -O /dev/null http://127.0.0.1:9200/healthz || exit 1

STOPSIGNAL SIGTERM
ENTRYPOINT ["/usr/local/bin/clack_server"]
