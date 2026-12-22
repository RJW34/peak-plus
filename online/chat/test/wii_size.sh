#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-or-later
# The chat core's size on the Wii: compiles online/chat (and ../json.c, the vendored Monocypher)
# with online/wii/build.sh's flags, links what the chat API reaches (--gc-sections, every function
# phase C2/C3 calls kept) and prints the sections, the size of ChatState, and every symbol left
# undefined (which must all be in the main module's libc.c). Output in $CHATOUT/wii (C:/t/chat).
#   CHATUP=<upstream/brawlonline.net> sh wii_size.sh
set -e
cd "$(dirname "$0")/.."
UP="${CHATUP:-../../upstream/brawlonline.net}"
LLVM="$(ls -d "$UP"/toolchains/kuribo-llvm-* | head -1)/bin"
OUT="${CHATOUT:-C:/t/chat}/wii"
mkdir -p "$OUT"
FLAGS="-target powerpc-gekko-ibm-kuribo-eabi -nostdlib -nodefaultlibs -ffreestanding -fno-builtin -fno-addrsig \
  -fno-exceptions -fno-unwind-tables -fdeclspec -Oz -msoft-float -Wall -Wno-unused-function -mlongcall \
  -I ../wii/include -I .. -c -x c -std=c99"
OBJS=""
for f in chat.c chat_crypto.c chat_text.c chat_quick.c ../json.c monocypher/monocypher.c monocypher/monocypher-ed25519.c; do
  o="$OUT/$(basename "$f" .c).o"
  "$LLVM/clang" $FLAGS -ffunction-sections -fdata-sections "$f" -o "$o"
  OBJS="$OBJS $o"
done
KEEP="chat_init chat_mix_entropy chat_key_hex chat_on_server_message chat_step chat_send chat_leave_match
  chat_connection_lost chat_any_reader chat_member chat_line_count chat_line chat_hidden_contains chat_hidden_apply
  chat_set_hidden chat_all_others_hidden chat_identity_parse chat_qc_set_defaults chat_qc_parse chat_qc_any
  chat_qc_tick chat_qc_press chat_qc_result chat_qc_defaults"
U=""
for k in $KEEP; do U="$U -u $k"; done
# sizeof(ChatState) on the Wii: the size of an array of that many bytes.
printf '#include "chat/chat.h"\n#include "chat/chat_quick.h"\nchar chat_state_size[sizeof(ChatState)];\nchar chat_qc_size[sizeof(ChatQcMessages)];\n' > "$OUT/probe.c"
"$LLVM/clang" $FLAGS -I . "$OUT/probe.c" -o "$OUT/probe.o"
"$LLVM/ld.lld" $OBJS --gc-sections -e chat_init $U --unresolved-symbols=ignore-all -o "$OUT/chat.elf"
PY="${PYTHON:-$(command -v python || command -v python3)}"
"$PY" -I - "$OUT/chat.elf" "$OUT/probe.o" $OBJS <<'PYEOF'
import struct, sys
def elf(path):
    d = open(path, 'rb').read()
    shoff, = struct.unpack_from('>I', d, 0x20)
    shentsize, shnum, shstrndx = struct.unpack_from('>HHH', d, 0x2E)
    sh = [struct.unpack_from('>IIIIIIIIII', d, shoff + i * shentsize) for i in range(shnum)]
    strtab = sh[shstrndx]
    name = lambda off, s=strtab: d[s[4] + off:d.index(b'\0', s[4] + off)].decode()
    secs = [(name(s[0]),) + s for s in sh]
    syms = []
    for s in secs:
        if s[2] == 2:  # SHT_SYMTAB
            link = sh[s[7]]
            for i in range(s[6] // 16):
                st_name, value, size, info, other, shndx = struct.unpack_from('>IIIBBH', d, s[5] + i * 16)
                syms.append((d[link[4] + st_name:d.index(b'\0', link[4] + st_name)].decode(), value, size, info, shndx))
    return secs, syms
def sizes(secs):
    t = {'text': 0, 'rodata': 0, 'data': 0, 'bss': 0}
    for s in secs:
        n, typ, flags, size = s[0], s[2], s[3], s[6]
        if not flags & 2: continue  # SHF_ALLOC
        if flags & 4: t['text'] += size
        elif typ == 8: t['bss'] += size
        elif flags & 1: t['data'] += size
        else: t['rodata'] += size
    return t
secs, syms = elf(sys.argv[1])
t = sizes(secs)
print('linked chat core (gc-sections, the API kept): .text %(text)d  .rodata %(rodata)d  .data %(data)d  (code+data %(sum)d)  .bss %(bss)d' % dict(t, sum=t['text'] + t['rodata'] + t['data']))
probe = {n: sz for n, v, sz, info, shndx in elf(sys.argv[2])[1]}
print('sizeof(ChatState) %d, sizeof(ChatQcMessages) %d (caller-owned, static)' % (probe['chat_state_size'], probe['chat_qc_size']))
for path in sys.argv[3:]:
    s = sizes(elf(path)[0])
    print('  %-22s .text %6d  .rodata %5d  .data %4d  .bss %4d' % (path.split('/')[-1], s['text'], s['rodata'], s['data'], s['bss']))
undef = sorted({n for n, v, sz, info, shndx in syms if shndx == 0 and n and (info >> 4) in (1, 2)})
print('undefined symbols:', ' '.join(undef) or '(none)')
PYEOF
