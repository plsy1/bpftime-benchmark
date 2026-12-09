# Step S9: weak loads of 1533's directory word and 1534's state word, closed by argument (2026-12-10)

**Outcome: not built.** The memory-model argument the plan asks for fails for both loads, so no
code is written and nothing is timed.

- **The step.** Plan step S9 (`gpu/opt-plan-20261207/PLAN.md`, section 4), opened by check K5.
- **The user's word.** 12-10, "昨晚S6之后继续推进其他步骤 不用问我": the remaining steps go ahead
  without asking.
- **What the step asked.** Whether two strong loads may become plain, weak loads:
  - 设备哈希表(1533)'s directory word, the header (`ld.relaxed.gpu.global.b64`);
  - 记录流(1534)'s reservation word, the hint (`ld.relaxed.gpu.global.b64`). S6 moved it into the
    probe.

  The plan wanted an argument against the writes that race with each load (1533's claim CAS and
  `st.release` of live; 1534's reservation add and the reader's close and reset), with mutation
  checks.
- **What K5 measured** with the weak forms (`gpu/opt-checks-20261207`):
  - 1533: lud 20-21% and tg 16-22% of the map's cost;
  - 1534: lud 10-13% and tg 20-22%.

## The argument (PTX ISA 9.5, chapter 8, "Memory Consistency Model")

All quotations are from the local copy of the PTX ISA.

1. **A plain `ld` is weak.** "The .weak, .volatile, .relaxed and .acquire qualifiers are mutually
   exclusive. When none of these is specified, the .weak qualifier is assumed by default." (the
   `ld` instruction). A strong operation is "a memory operation with a .relaxed, .acquire,
   .release, .acq_rel, .volatile, or .mmio qualifier" (8.4).
2. **A weak load racing a strong write is a data race.**
   - "Two operations are said to be morally strong relative to each other if … each operation is
     strong and specifies a scope that includes the thread executing the other operation" (8.7).
   - "Two conflicting memory operations are said to be in a data-race if they are not related in
     causality order and they are not morally strong" (8.7.1).
   - The probe's load and the other thread's CAS, add or store are not related in causality
     order. That is the point of reading the word at all.
3. **A uniform-size data race is not undefined behaviour, but it gives no atomicity.**
   - The model's axioms "are sufficient to describe the behavior of a PTX program with only
     uniform-size data-races" (8.7.2).
   - Single-copy atomicity, however, is stated only for morally strong operations: "Conflicting
     morally strong operations are performed with single-copy atomicity. When a read R and a write
     W are morally strong, then the following two communications cannot both exist … R reads any
     byte from W. R reads any byte from any write W' which precedes W in coherence order" (8.10.3).
   - The axiom is stated byte by byte ("R reads any byte from W"), so the model reasons about the
     bytes of a read, and it rules out a read mixing two writes' bytes only for morally strong
     pairs. Chapter 8's opening ("each read operation returns the value committed by some write
     operation to the same memory location") does not close the gap: it is the axiom 8.10.3 that
     makes an 8-byte read one write's, and only for morally strong operations.
   - So for a weak read in a race the model does not guarantee a whole value: its eight bytes may
     come from different writes (a torn read). The safety argument needs that guarantee, so it
     fails; whether the Orin ever tears such a load is a separate question (item 6).
4. **1533's header, torn, can name another key's live slot.**
   - The header is `key << 32 | row << 3 | state` (`gpu_devhash_layout.h`). A slot's header goes
     through 0 → claiming(K, row 0) → live(K, row).
   - A read whose high bytes come from the initial 0 and whose low bytes come from live(K, row) is
     live(0, row). Lookups of key 0 probe that slot when it lies on key 0's path.
   - A lookup of key 0 would then take K's row: the program adds to another key's value, or reads
     it.
   - The inline hit path, and S5's bound words, trust a live header whose key field matches. A
     forged match is undetectable there. The argument fails.
5. **1534's word, torn, can hold a count no thread ever saw.**
   - The word is `COUNT << 6 | LAP << 2 | CLOSED << 1 | BUF`, and COUNT spans every byte.
   - A read mixing bytes of two counts (for example across 255 → 256, or a reader's reset to 0)
     can exceed CAP while the stream never held that count. The hint then refuses an attempt as
     FULL while the stream has room.
   - Mixing the CLOSED byte of one value with the count bytes of another can also attribute a
     refusal to the wrong row.
   - **The accounting survives:** every attempt is still counted once (the hint's refusal counts a
     row; a call reaches `emit`, whose reservation is an `atom`).
   - **But a record is refused that no state of the stream refused.** A stale strong read can
     refuse only on a state that really existed. So 1534's refusal is no longer a statement about
     the stream. The argument fails for the property the stream promises: `recstream.cu` defines
     W1 as "a hint only (closed: F2; COUNT >= CAP: F1)", and a forged COUNT is neither.
6. **Why no mutation check is run.** The question is what the model allows, not what this GPU
   does. An aligned 8-byte load on the Orin is very likely not torn in practice, so a test there
   would pass whichever way the argument went, and prove nothing about the model. K5 measured the
   weak forms' speed, and nothing here changes that measurement.

## What would make a weak load usable (not built; for the user)

- **An implementation-specific argument instead of the model's.**
  - The claim would be that aligned 8-byte global loads on sm_87 are single-copy atomic in
    hardware.
  - That claim is not in the PTX ISA. It would need NVIDIA's documentation of the hardware, or
    the user's acceptance of the risk.
- **A layout whose decisive bits fit a unit a weak read cannot tear.**
  - The model states no atomicity for weak reads at any size. Only a single byte is safe, because
    it can only be one write's.
  - 1533's key does not fit a byte.
  - 1534's CLOSED flag would, but FULL needs the count.
- **Neither is pursued.** Each changes what the maps promise, or rests on something outside the
  model. That decision belongs to the user.

## Not concluded here

- Whether the Orin ever tears an aligned 8-byte load (not measurable this way).
- Other loads of the maps.
- The acceptance of section 5 of the plan.
