# Sega CD mod binding

The application initializes the existing Genesis preloaded mod catalog and binds
the existing recomp-mod-core transaction runtime. It does not introduce a new
package format or transaction implementation. Choices remain staged for the
next start; no additional mod package is bundled by this integration.

The game id is the settings filename without `-settings.ini`. Input identity is
SHA-256 of the concatenated original BIOS and disc SHA-256 values; BIOS-only
applications use 32 zero disc bytes. Disk inputs are never destinations.

Trusted engine hooks submit resolved batches, including later runtime batches, through
`segacd_mod_apply`, using the existing `rmod_patch` and `rmod_hook` structures.
Spaces are `main-ram` (`ram` is its canonicalized compatibility alias),
`prg-ram`, `word-ram`, `z80-ram`, `bios`, and `program.<recipe-image-name>`.
RAM uses physical backing-storage offsets. Every write starts a new native
code epoch, so compiled code over changed bytes is re-proven before it runs. The common runtime checks expected
bytes and conflicting claims, returns the plan fingerprint, and restores bytes
on transaction failure. Trusted hook callbacks retain the core's non-throwing
and private-state rollback contract. Each batch checks the current expected
bytes and conflicts within that batch, like the Genesis API; a deliberate
later update must name the bytes the previous batch left. Hook callbacks are
scoped to their batch and are not reactivated by later program loads.
Register package/feature owners with
`segacd_mod_owner` so refusals appear on their existing Mods rows.

Program images have lazily loaded, qualified original copies. Their data
overlays are staged transactionally and checked again against guest bytes
when the program is loaded. The host may call `segacd_mod_program_loaded` at
an explicit load boundary. The application's existing host-advance observer
also recognizes entry into a complete original image at a safe CPU boundary,
then applies its changed data ranges before the next operation. It checks
each entry episode once, so a guard refusal leaves the game running and
reports the refusal on the registered Mods rows. Re-entering a copy this
session already patched is valid when every byte it changed still holds its
applied value; changes from a later batch are then applied, guarded by those
bytes. A noncontiguous program view reports that an explicit load
notification is required.

Automatic recognition covers contiguous Main work RAM, Main 2-Mbit Word RAM
and Sub PRG RAM. Banked 1-Mbit program views, relocated/partially initialized
images, or programs that finish between observed boundaries need an explicit
load notification; physical RAM writes remain available. This is data-overlay
support, not a new recompiler or a rewrite of native functions. Capture-only
images without an original-input binding are not program targets.

With no program overlay selected, the original host-advance callback remains
installed. The no-mod execution path does not poll program images or perform
memory transactions. The application opens its ordinary launcher/image picker;
it does not opt into the toolchain/setup wizard.
