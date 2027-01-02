#!/bin/sh
# scripts/docker-image.sh: what it would run, and what it refuses (no Docker needed).
set -u
here=$(cd "$(dirname "$0")" && pwd)
script=$here/../scripts/docker-image.sh
fail() { printf 'FAIL: %s\n' "$*" >&2; exit 1; }
contains() { printf '%s' "$1" | grep -q -F -- "$2" || fail "expected '$2' in: $1"; }
lacks() { ! printf '%s' "$1" | grep -q -F -- "$2" || fail "did not expect '$2' in: $1"; }

# a multi-architecture push to a registry the caller names
out=$(DRY_RUN=1 REGISTRY=registry.example.lan:5000 TAG=v1 sh "$script" push) || fail "push dry run failed"
contains "$out" "docker buildx build"
contains "$out" "--platform linux/arm64,linux/amd64"
contains "$out" "-f userspace/Dockerfile"
contains "$out" "-t registry.example.lan:5000/ub320i-stream:v1"
contains "$out" "-t registry.example.lan:5000/ub320i-stream:latest"
contains "$out" "--push"

# custom image name, platforms and a registry path
out=$(DRY_RUN=1 REGISTRY=reg.lan/team IMAGE=tuner TAG=2.0 PLATFORMS=linux/arm64 sh "$script" push) || fail "custom push failed"
contains "$out" "--platform linux/arm64 "
contains "$out" "-t reg.lan/team/tuner:2.0"

# a registry without TLS uses buildx's insecure output form
out=$(DRY_RUN=1 REGISTRY=10.0.0.5:5000 TAG=v1 INSECURE_REGISTRY=1 sh "$script" push) || fail "insecure push failed"
contains "$out" "registry.insecure=true"
contains "$out" "name=10.0.0.5:5000/ub320i-stream:v1,10.0.0.5:5000/ub320i-stream:latest"
lacks "$out" "--push"

# a local build never touches a registry
out=$(DRY_RUN=1 TAG=dev sh "$script" build) || fail "build dry run failed"
contains "$out" "docker build -f userspace/Dockerfile -t ub320i-stream:dev -t ub320i-stream:latest ."

# the default tag is never empty or invalid
out=$(DRY_RUN=1 REGISTRY=r.lan sh "$script" push) || fail "default tag failed"
printf '%s' "$out" | grep -Eq -- '-t r\.lan/ub320i-stream:[A-Za-z0-9_][A-Za-z0-9._-]* ' || fail "bad default tag: $out"

# refusals
DRY_RUN=1 sh "$script" push > /dev/null 2>&1 && fail "push without REGISTRY must fail"
DRY_RUN=1 sh "$script" > /dev/null 2>&1 && fail "no command must fail"
DRY_RUN=1 sh "$script" frobnicate > /dev/null 2>&1 && fail "an unknown command must fail"
for bad in 'reg.lan; rm -rf /' 'reg lan' 'reg.lan/$(id)' '"x"' 'http://reg.lan'; do
    DRY_RUN=1 REGISTRY="$bad" sh "$script" push > /dev/null 2>&1 && fail "registry '$bad' must be rejected"
done
DRY_RUN=1 REGISTRY=r.lan TAG='v1 --push' sh "$script" push > /dev/null 2>&1 && fail "a tag with spaces must be rejected"
DRY_RUN=1 REGISTRY=r.lan IMAGE='Bad_Name' sh "$script" push > /dev/null 2>&1 && fail "an uppercase image name must be rejected"
DRY_RUN=1 REGISTRY=r.lan PLATFORMS='linux/arm64;ls' sh "$script" push > /dev/null 2>&1 && fail "odd platforms must be rejected"

# works from any directory
(cd / && DRY_RUN=1 REGISTRY=r.lan TAG=x sh "$script" push) | grep -q "userspace/Dockerfile" || fail "must run from any directory"

echo "UB320-i docker image script tests: PASS"
