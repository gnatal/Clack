#!/usr/bin/env bash
# Part 20: Automated desktop smoke checks (sign-in, calls, theme JSON import,
# file attachments, and fractional HiDPI scale checks) for CI & local runs.
#
#   tools/ci/smoke_desktop.sh <build-dir>
set -euo pipefail

build_dir="$(cd "${1:?usage: smoke_desktop.sh <build-dir>}" && pwd)"

echo "== [1/5] Base CLI + loopback hub smoke"
bash "$(dirname "$0")/smoke.sh" "${build_dir}"

echo "== [2/5] Sign-in, E2EE & loopback hub integration"
ctest --test-dir "${build_dir}" --output-on-failure -R "^(test_auth|test_e2ee|test_hub|test_part15)$"

echo "== [3/5] Calls & Group Huddles media pipeline"
ctest --test-dir "${build_dir}" --output-on-failure -R "^(test_call_dsp|test_jitter|test_group_media_crypto|test_screen_annotate|test_part19)$"

echo "== [4/5] VS Code JSON theme import & rich text"
ctest --test-dir "${build_dir}" --output-on-failure -R "^(test_theme|fuzz_theme_json_replay|test_rich_text|test_mentions)$"

echo "== [5/5] Attachments, OS notifications & fractional HiDPI text cache"
ctest --test-dir "${build_dir}" --output-on-failure -R "^(test_attachment|test_os_notify|test_text_cache|test_atlas_cache)$"

echo "smoke_desktop: all checks passed"
