#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-or-later
set -euo pipefail
here="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
sdk="$here/third_party/ps5-opengl"
mkdir -p "$here/third_party"
if [ ! -d "$sdk" ]; then
  git clone -q https://github.com/darkxex/ps5-opengl "$sdk"
fi
git -C "$sdk" checkout -q 6b6bb20
cd "$sdk"
python3 -I - <<'PY'
import importlib.util
spec = importlib.util.spec_from_file_location("fetch", "tools/fetch-sources.py")
fetch = importlib.util.module_from_spec(spec)
spec.loader.exec_module(fetch)
(fetch.ROOT / "third_party").mkdir(exist_ok=True)
for name in ("opengnm-psbc", "opengnm", "SPIRV-Headers", "Vulkan-Headers"):
    fetch.fetch_repo(name, fetch.PINS["repositories"][name])
PY
