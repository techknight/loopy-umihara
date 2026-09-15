#!/bin/bash
# Shanghai: Triple Threat for the Casio Loopy
# Copyright (C) 2026 Derek Quenneville
# SPDX-License-Identifier: GPL-2.0-or-later
# Point git at the repository's hooks (scripts/hooks/).
set -e
cd "$(dirname "$0")/.."
git config core.hooksPath scripts/hooks
chmod +x scripts/hooks/* scripts/*.sh
echo "hooks installed: $(git config core.hooksPath)"
