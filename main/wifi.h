// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// At the start, after the BSP: the launcher can leave the radio on, and its
// link shares the SD/MMC controller with the card.
void wifi_radio_off(void);
