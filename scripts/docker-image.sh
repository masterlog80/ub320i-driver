#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
#
# Build, and push to your own registry, the UB320-i tuner service image (userspace/Dockerfile).
#
#   scripts/docker-image.sh build     # an image for this machine: ub320i-stream:<tag>
#   REGISTRY=registry.example.lan:5000 scripts/docker-image.sh push
#                                     # multi-architecture image pushed to REGISTRY
#
# Environment:
#   REGISTRY           registry host[:port][/path], required for "push" (never hard-coded here)
#   IMAGE              image name            (default ub320i-stream)
#   TAG                image tag             (default: git describe, else "latest")
#   PLATFORMS          target platforms      (default linux/arm64,linux/amd64)
#   INSECURE_REGISTRY  1 = the registry speaks plain HTTP or has a self-signed certificate
#   DRY_RUN            1 = print the command instead of running it
#
# "push" needs Docker with buildx. Building for a platform other than this machine's needs
# QEMU emulation once:  docker run --privileged --rm tonistiigi/binfmt --install all
# The image contains the firmware (see the Legal note in README.md): use a registry you control.
set -eu

cd "$(dirname "$0")/.."

IMAGE=${IMAGE:-ub320i-stream}
PLATFORMS=${PLATFORMS:-linux/arm64,linux/amd64}
REGISTRY=${REGISTRY:-}
INSECURE_REGISTRY=${INSECURE_REGISTRY:-0}
DRY_RUN=${DRY_RUN:-0}
TAG=${TAG:-$(git describe --tags --always 2>/dev/null || echo latest)}

die() { printf 'docker-image.sh: %s\n' "$*" >&2; exit 2; }

valid() { # valid VALUE PATTERN-NAME
    printf '%s' "$1" | grep -Eq "$2"
}
valid "$IMAGE" '^[a-z0-9][a-z0-9._-]*$' || die "IMAGE must be lowercase letters, digits, . _ -"
valid "$TAG" '^[A-Za-z0-9_][A-Za-z0-9._-]*$' || die "TAG has characters a tag cannot contain"
valid "$PLATFORMS" '^[a-z0-9/,.]+$' || die "PLATFORMS must look like linux/arm64,linux/amd64"
if [ -n "$REGISTRY" ]; then
    valid "$REGISTRY" '^[A-Za-z0-9._:-]+(/[A-Za-z0-9._-]+)*$' || die "REGISTRY must be host[:port][/path], nothing else"
fi

run() {
    if [ "$DRY_RUN" = 1 ]; then
        printf '%s\n' "$*"
    else
        "$@"
    fi
}

case "${1:-}" in
build)
    run docker build -f userspace/Dockerfile -t "$IMAGE:$TAG" -t "$IMAGE:latest" .
    ;;
push)
    [ -n "$REGISTRY" ] || die "set REGISTRY (for example REGISTRY=registry.example.lan:5000)"
    ref="$REGISTRY/$IMAGE"
    if [ "$DRY_RUN" != 1 ]; then
        command -v docker > /dev/null 2>&1 || die "docker is not installed"
        docker buildx version > /dev/null 2>&1 || die "docker buildx is required (apt install docker-buildx-plugin)"
    fi
    if [ "$INSECURE_REGISTRY" = 1 ]; then
        run docker buildx build --platform "$PLATFORMS" -f userspace/Dockerfile \
            --output "type=image,name=$ref:$TAG,$ref:latest,push=true,registry.insecure=true" .
    else
        run docker buildx build --platform "$PLATFORMS" -f userspace/Dockerfile \
            -t "$ref:$TAG" -t "$ref:latest" --push .
    fi
    ;;
*)
    die "usage: $0 build | push   (see the comments at the top of this file)"
    ;;
esac
