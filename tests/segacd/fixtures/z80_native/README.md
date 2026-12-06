# Generated native Z80 fixtures

The build generates flat-step outputs from the synthetic byte images embedded in
`tests/segacd/z80_native_test.c`: `ED A0 00 00` (LDI followed by NOPs) and
`FB 76 DB 01 D3 01 00 00` (EI; HALT; `IN A,(1)`; `OUT (1),A`; NOPs). They
contain no game or BIOS bytes.

`z80_fixture_generate.c` calls the pinned shared decoder/emitter API. The four
C/header outputs live under the build tree; no private generator binary or
generated source checkout is needed. Instruction semantics are not handwritten
in the test.

The existing terminal-miss assertions build as the explicitly named
`segacd_z80_native_qa_stop_test`. The CTest name remains `segacd_z80_native`;
no assertions are removed. Normal player/machine targets retain HLE with
counted fallback. Building this target does not run a test suite.
