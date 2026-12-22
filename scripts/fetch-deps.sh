#!/usr/bin/env bash
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_ROOT="$(cd "${SCRIPT_DIR}/.." && pwd)"
LOCK_PATH="${REPO_ROOT}/deps.lock"
CLAP_DIR="${REPO_ROOT}/libs/clap"
CLAP_HDR="${CLAP_DIR}/include/clap/clap.h"

if [[ -f "${CLAP_HDR}" ]]; then
    echo "clap already present at ${CLAP_DIR}"
    exit 0
fi

if [[ ! -f "${LOCK_PATH}" ]]; then
    echo "Missing deps.lock at ${LOCK_PATH}" >&2
    exit 1
fi

CLAP_REPO=""
CLAP_REF=""
while IFS='=' read -r key val; do
    key="${key#"${key%%[![:space:]]*}"}"
    key="${key%"${key##*[![:space:]]}"}"
    val="${val#"${val%%[![:space:]]*}"}"
    val="${val%"${val##*[![:space:]]}"}"
    [[ -z "${key}" || "${key}" == \#* ]] && continue
    case "${key}" in
        CLAP_REPO) CLAP_REPO="${val}" ;;
        CLAP_REF)  CLAP_REF="${val}" ;;
    esac
done < "${LOCK_PATH}"

if [[ -z "${CLAP_REPO}" || -z "${CLAP_REF}" ]]; then
    echo "deps.lock must define CLAP_REPO and CLAP_REF" >&2
    exit 1
fi

mkdir -p "$(dirname "${CLAP_DIR}")"
echo "Fetching ${CLAP_REPO} @ ${CLAP_REF} into ${CLAP_DIR} ..."
git clone --depth 1 --branch "${CLAP_REF}" "${CLAP_REPO}" "${CLAP_DIR}"

if [[ ! -f "${CLAP_HDR}" ]]; then
    echo "Expected header missing after clone: ${CLAP_HDR}" >&2
    exit 1
fi

echo "FETCH_DEPS_OK"
