// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 RJW34
//
// chat_peer: our C chat member (online/chat) on stdin and stdout, for interop/ (Brawl Online's Rust
// mm request parser and mmclient's chat member on the other side). One command per line, answered
// by any number of output lines and then "DONE":
//   INIT <uid> <identity seed hex> <random seed hex>
//   MM <json>        a message from mm (then chat_step with no budget limit)
//   SEND <text>      chat_send: "SENT <result>" (0 sent, 1 empty, 2 no group, 3 no readers, 4 too fast)
//   LOST | LEAVE     chat_connection_lost | chat_leave_match
// Output: "KEY <hex>" (chat_key_hex, after INIT), "OUT <json>" for each message to mm, and
// "LINE <kind> <name>\t<text>" for each line added (kind 0 message, 1 own, 2 system).
#include <cstdio>
#include <iostream>
#include <string>

extern "C" {
#include "../chat.h"
}

static ChatState st;
static uint32_t lines_seen;

static void out(void*, const char* json, uint32_t len)
{
  std::printf("OUT %.*s\n", static_cast<int>(len), json);
}

static void unhex(const std::string& h, uint8_t* b)
{
  chat_unhex(b, h.data(), static_cast<uint32_t>(h.size()), 32);
}

static void flush_lines()
{
  // Every line added changes lines_serial by one (a group's end clears them, and changes it too).
  const uint32_t added = st.lines_serial - lines_seen, n = chat_line_count(&st);
  for (uint32_t i = added < n ? n - added : 0; i < n; ++i)
  {
    const ChatLine* l = chat_line(&st, i);
    std::printf("LINE %d %s\t%s\n", l->kind, l->name, l->text);
  }
  lines_seen = st.lines_serial;
}

int main()
{
  std::setvbuf(stdout, nullptr, _IONBF, 0);
  std::string line;
  uint32_t now = 1000;
  while (std::getline(std::cin, line))
  {
    if (!line.empty() && line.back() == '\r')
      line.pop_back();
    now += 100;
    if (line.rfind("INIT ", 0) == 0)
    {
      char uid[64], a[80], b[80];
      uint8_t id[32], rnd[32];
      std::sscanf(line.c_str() + 5, "%63s %79s %79s", uid, a, b);
      unhex(a, id);
      unhex(b, rnd);
      chat_init(&st, id, rnd, uid, out, nullptr, nullptr);
      lines_seen = st.lines_serial;
      std::printf("KEY %s\n", chat_key_hex(&st));
    }
    else if (line.rfind("MM ", 0) == 0)
    {
      const std::string json = line.substr(3);
      chat_on_server_message(&st, json.data(), static_cast<uint32_t>(json.size()), now);
    }
    else if (line.rfind("SEND ", 0) == 0)
    {
      const std::string text = line.substr(5);
      std::printf("SENT %d\n", chat_send(&st, text.data(), static_cast<uint32_t>(text.size()), now));
    }
    else if (line == "LOST")
      chat_connection_lost(&st);
    else if (line == "LEAVE")
      chat_leave_match(&st);
    while (chat_step(&st, now, 1000))
      ;
    flush_lines();
    std::printf("DONE\n");
  }
  return 0;
}
