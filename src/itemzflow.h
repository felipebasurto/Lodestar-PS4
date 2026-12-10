/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 gasb07
 * Read-only itemzflow detection (PANEL-17). Never writes, locks or deletes anything. */
#pragma once

/* itemzflow's title id. */
#define ITEMZFLOW_TID "ITEM00001"

/* 1 when itemzflow is installed: ITEM00001 registered in app.db (the caller's read-only
 * lookup result) or a folder of that name under user_app_dir. */
int itemzflow_present(int db_registered, const char *user_app_dir);
