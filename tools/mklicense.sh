#!/usr/bin/env bash
# SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
# SPDX-License-Identifier: MIT
#
# Writes metadata/LICENSE, the licence file that goes into the app
# repository package with the binary: the overview (LICENSE), then the full
# text of every licence of the parts, also those of port-kit and of the
# libraries in ioquake3 (tools/licences).
#   tools/mklicense.sh

set -euo pipefail
cd "$(dirname "$0")/.."

out=metadata/LICENSE
{
    cat LICENSE
    for f in LICENSES/*.txt port-kit/LICENSES/BSD-2-Clause.txt tools/licences/*.txt; do
        printf '\n\n==============================================================================\n%s\n==============================================================================\n\n' "$(basename "$f" .txt)"
        cat "$f"
    done
} > "$out"
echo "$out: $(wc -c < "$out") bytes"
