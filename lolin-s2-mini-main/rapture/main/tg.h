/*
 * Telegram bot in the controller. With a token (set from the app, kept in NVS,
 * never sent back) this board long-polls Telegram and answers:
 *   "<device name>"  -> that device's screen as text (this board or any
 *                       controller on the LAN, found over mDNS)
 *   "все"            -> every device's screen
 *   "/start", "список", "/list" -> the device names
 * The same token can be on every controller: they find each other over mDNS
 * (TXT "tgbot") and the one with the lowest id polls; if it goes away the next
 * one takes over within ~30 s. Telegram allows only one poller per token.
 * A device is asked by its name in square brackets: "[Zap 61b550]", "[все]".
 */
#pragma once
#include "cJSON.h"

void tg_start(void);
const char *tg_set_token(const char *token);   /* "" = bot off; NULL = ok */
cJSON *tg_status_json(void);
