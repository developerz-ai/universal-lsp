#!/usr/bin/env bash
# Build and push one service image.
set -euo pipefail

source "$(dirname "$0")/lib/log.sh"
. ./lib/registry.sh
source lib/colors.sh

readonly REGISTRY="${REGISTRY:-registry.local}"
TAG="${1:-latest}"
export DEPLOY_ENV="${DEPLOY_ENV:-staging}"

usage() {
  echo "usage: deploy.sh [tag]" >&2
}

function build_image {
  local name="$1"
  docker build -t "$REGISTRY/$name:$TAG" .
}

push_image() {
  local name="$1"
  if ! registry_login "$REGISTRY"; then
    log_error "login failed"
    return 1
  fi
  docker push "$REGISTRY/$name:$TAG"
}

main() {
  if [[ $# -gt 1 ]]; then
    usage
    exit 2
  fi
  build_image api
  push_image api
  log_info "deployed to $DEPLOY_ENV"
}

main "$@"
