# Static census of uprobe entry instructions (12-11)

For every defined STT_FUNC symbol (.dynsym and .symtab) of every x86-64 ELF in 11 image file systems
(IMAGES.txt; exported with docker create/export, never run) and the host's /usr (Debian 13), census.py reads the
entry instruction and classifies it by Linux 6.12 arch/x86/kernel/uprobes.c rules (emulated: jmp/call/jcc rel,
0x90, push reg; otherwise single-stepped). Entries starting with endbr64 are also classified at +4.
detail.py prints per-set shares (detail.txt). Counts are per symbol, per image (shared libraries repeat across images).

Single-stepped today 39-100% of entries (Ubuntu 24.04 and Fedora 42 bases 99-100%); with probes at +4, 34-49%;
if the kernel emulated endbr64, 0-44%. Debian 13's SSL_read has sub at +4 (no frame pointer); Ubuntu's has push.
An independent byte-level checker matched the 6.12 rules exactly on ~550k entries; 7.2 rules and attach-rejected
cases move results < 0.1 pt; excluding .cold symbols < 0.6 pt.
