# Running GD-ROM games over dc-load-ip

Status: works on hardware, 2026-12-08: the resident test passes and SA2 plays. Branch `feat/dreamcast-gd-games`, based on `feat/dreamcast-loader-readiness`.

## Goal

Run a Katana/Shinobi game's `1ST_READ.BIN` over the network, with its disc served from a GDI on the host:

```
kos-tool -t <ip> -a 0x8c010000 -x 1ST_READ.BIN -i disc.gdi
```

The first target is the Sonic Adventure 2 GCC port (dfchil/sonic-adventure-2).

## What the game needs from the GD syscalls

Shinobi calls the BIOS GD vector at 0x8c0000bc (`sdk/shinobi/gdc_lib.src`) with R7 = function 0-10:

| R7 | Call | Behaviour needed |
|---|---|---|
| 0 | `ReqCmd(cmd, param)` | return a request id ≥ 1 (0 means failure) |
| 1 | `GetCmdStat(id, stat)` | 0 idle, 1 busy, 2 done, 3 streaming, 4 aborted, -1 failed; `stat[2]` = bytes moved |
| 2 | `ExecServer()` | nothing |
| 3 | `InitSystem()` | nothing |
| 4 | `GetDrvStat(info)` | return 0; `info[0]` drive state, `info[1]` disc type, 0x80 for GD-ROM |
| 5 | `G1DmaEnd(func, arg)` | call `func(arg)` if set |
| 6 | `ReqDmaTrans(id, {buf, n})` | streams only |
| 7 | `CheckDmaTrans(id, &size)` | streams only |
| 8 | `ReadAbort(id)` | the request goes idle |
| 9 | `Reset()` | nothing |
| 10 | `ChangeDataType(param)` | return 0 |

`ReqCmd` commands used by Shinobi's `gdctl.c`:
- 16 PIO read `{fad, n, buf, 0}` and 17 DMA read `{fad, n, phys addr, 0}`. Shinobi invalidates the operand cache of a DMA buffer right after `ReqCmd` returns, so the data must reach RAM uncached (written through P2), as a real DMA would.
- 19 GETTOC2 `{area, buf}`. The high-density area must put track 3 at FAD 45150.
- 24 INIT.
- 27 SEEK.
- 28 stream read.
- 20/21/22/23 audio.
- 34 GETSCD, 36 GET_POS, 40 GET_VERS (a version string such as "GDC Version 1.10 1999-03-31").

SA2 reads only with `gdFsRead`/`gdFsReqRd32`, which use commands 16 and 17. Stream reads (28, `ReqDmaTrans`, `CheckDmaTrans`) can stay unsupported at first. `gdFsInit` needs INIT to complete, `GetDrvStat` to report disc type 0x80, GET_VERS, and a high-density TOC.

## The loader cannot stay resident

The loader is linked at 0x8c004000, runs to its stack top at 0x8c00f400, and is 42.5 KB. SA2 uses parts of that memory itself (from its address census, `config/addresses.txt`):

| Address | Use |
|---|---|
| 0x8c0080f0-0x8c0080ff | the app-root record that `gdFsInit` reads; on a real boot, the end of IP.BIN's header. A 1 at 0x8c0080fc would make it mount another root |
| 0x8c008200-0x8c0082cf | the ntUtl record, written by `ntUtlInit` at every start |
| 0x8c008300- | where the dial-up loader is read and run (online play only) |
| 0x8c00c000-0x8c00f400 | the startup stack, which `strt2.c` fills with "SEGA" before `main` |
| 0x8c00f400- | the vector table (VBR) and, at 0x8c00fc00-0x8c00fff8, the overlay library table |

What stays free is 0x8c004000-0x8c008000 (16 KB) and 0x8c008400-0x8c00c000 (15 KB).

## Design: a resident the host uploads with the game

The GD emulation runs in a separate program, the **GD resident**, built from the loader's own sources (GD emulation, packet path, adapter drivers) with a resident build flag. The host uploads it with the game, and the loader runs it like any program. The loader itself is unchanged.

The resident's image (`client/dreamcast/resident/`, `make -C client/dreamcast resident`) has three parts:
- **boot**, run where the host put it, at the staging address 0x8cfe0000
- **low**, 0x8c004000-0x8c008000: the header and most of the text
- **high**, 0x8c008400-0x8c00c000: the BBA and LAN adapter drivers' text, then all rodata, data and bss

A window that overflows fails the link. The resident links only the code it needs, so nothing in it can call into the loader. It runs on the caller's stack: the game's own, inside a GD call.

### Start

The host uploads the program at its address (0x8c010000 for a game), then the resident's image at 0x8cfe0000, with its parameter block (entry, flags) patched in, and executes the image. The program must lie within 0x8c00f400-0x8cfe0000. The boot part:

1. checks the parameter block and the loader's info block (pointer at 0x8c00400c), and gives up through the loader's exit if either is wrong
2. copies the loader's image (0x8c004000-0x8c00f400) to the save area at 0x8cff0000
3. masks interrupts, copies low and high to their windows, zeroes the bss, and writes the caches back

The resident then:

4. takes the console and host IPs and ports from the info block, and checksums the save area and the boot part
5. starts the adapter again, and finds the host's MAC by ARP (the host must be on the console's subnet)
6. reads IP.BIN's first sector (FAD 45150) and copies its first 0x400 bytes to 0x8c008000, as the boot ROM does
7. points 0x8c0000bc at its GD entry, writes the caches back, and jumps to the program much as `go.S` starts one: r15 and VBR at 0x8c00f400, FPSCR 0x40000, and PR set to the resident's exit. Its SR is 0x600000f0, not go.S's 0x500000f0: a KOS program clears SR.BL as it starts, but a Katana game never does, and with BL set no interrupt reaches it. SR.RB is set, so the game runs in register bank 1

A game counts on bank 1. SR.RB is set at reset, and a game shows that the boot ROM leaves it so: SA1's near clippers clear SR.RB as they start and set it as they end, whatever it was. Started in bank 0, the original SA1 came out of its first clipped model in bank 1, with R0-R7 that were not its own, and stopped in its first attract event.

The boot ROM's GD functions use no FPU register, and a game counts on that. The resident's copies do use them: FR0-FR7 of bank 0, under its own FPSCR 0x40000. So its GD entry and its `write` save and restore those eight, with the caller's FPSCR, MACH and MACL. A caller may run with FPSCR.FR set, and bank 0 is then its back bank, where Ninja keeps the current matrix. Without the save, a read left sector data there: SA1's port lost its 3D picture in the first attract demo, because the view matrix took a NaN from it and never recovered.

Like the loader's `dc_execute`, it starts the program with the caches as they are: the loader turns both off (CCR 0x808) before it runs anything, so a program turns them on itself, as KOS and Katana do.

Syscall requests carry seq ids from 0x40000000 up, so the host never drops them as older than the loader's last request.

### The network under a game

A Katana game's `syHwInit2` runs `syExtChkInit`, which probes the expansion slots. It finds the BBA's GAPS bridge at 0xa1001400, masks its interrupt, and writes 0x5a14a500 to 0xa1001418, which turns the bridge off. That is harmless on a normal boot, but it takes the resident's network away.

So before each use of the network, the resident checks bit 0 of 0xa1001418. If the bridge is off, it sets the BBA up again (`rtl_bb_revive`: `rtl_bb_init`, then up to two seconds for the link). That restarts auto-negotiation, and a request sent while the link is down is lost. So the resident's wait for a reply (`kos_syscall_wait_resident`) gives up after two seconds, or as soon as the link comes back, and sends the same request again with the same seq id. A host that already served it replays its reply.

Inside a GD call the resident uses the network, also from Shinobi's vertical-blank server. While one call is using it, a call from an interrupt neither moves data nor sends a trace line.

### Exit

A program ends when it returns, or when the host ends it. On its first SIGINT or SIGTERM, kos-tool answers the program's next disc read with `GD_RESIDENT_QUIT`, and the resident ends the program from inside that read, as if it had returned 0. A second signal ends kos-tool as it always did, for a program that reads nothing more.

Either way the resident:
- masks interrupts and moves to a stack of its own at 0x8c800000: a game's stack may lie where the loader's copy goes
- quiets the hardware, which a program that is ended has not shut down: it masks every Holly interrupt, turns the G2, Maple and PVR DMA channels off, holds the AICA's CPU in reset with every channel keyed off, and resets the PVR
- if the save area or the boot part no longer checksums as at the start, reads both back from the host
- sends PROGEXIT (DC22) with the return code
- if both checksum now, copies the loader back and jumps to its entry, which restarts the loader as when any program returns

A game overwrites the save area and the boot part: both lie at the top of memory, which a game takes for itself. So at the start, once the network is up, the resident writes both to the file `gd-resident.save` on the host, through the loader's file syscalls, and it removes the file as it ends. The file lands where kos-tool opens a relative path: its working directory, unless a path mapping is set. It is 47 KB, and a run that is killed or restarted leaves it behind.

So a game's run can end without a restart of the console:

```sh
kos-tool -t 10.0.0.183 -a 0x8c010000 -x 1ST_READ.BIN -i game.gdi &
...
kill %1        # SIGTERM: the game ends in its next disc read
wait %1        # kos-tool prints "Program returned 0" and exits; the loader is back
```

The game must read the disc after the signal. One that streams its music does so within a second or two; one that sits in a menu without sound may not read at all. If kos-tool has not exited after some seconds, signal it again and restart the console as before.

### Resident header

A test program reaches the resident through a header at 0x8c004000. Its magic is not dcload's 0xdeadbeef, so KOS does not take it for a loader. The header gives:
- the GD entry
- `write(fd, buf, n)` (DC02, for output on the host's console)
- the exit path

## Host

`-i` accepts a `.gdi` (done):
- The host parses the tracks.
- FAD f maps to LBA = f - 150, then to the track with the largest start LBA ≤ LBA.
- The offset in that track's file is (LBA - start) × sector size, plus 16 for a raw mode 1 sector or 24 for mode 2.
- `DC24` (NET_SYSCALL_CDFSTOC) returns an area's TOC.
- `make -C host test` checks it, against a GD-ROM dump as well with `CDFS_TEST_GDI=`.

`.iso` keeps today's behaviour.

With a `.gdi` and `-x`, kos-tool uploads the program, then starts it under the resident (`host/src/gd_resident.c`). The resident is built into kos-tool, as the loader firmware is: build it with `make -C client/dreamcast resident` before the host. `KOSTOOL_GD_RESIDENT=<dc-gd-resident.bin>` uses another one.

## Testing

1. Host tests of the image layer (done).
2. A raw test program run under the resident, `client/examples/gd-resident-test`, with the disc `make_gdi` writes for it (three tracks: data, audio, and data from LBA 45000). Like Shinobi, it calls the GD vector: INIT, drive status, version, both TOC areas, PIO and DMA reads (DMA into dirty cache lines, and unaligned), reads past the disc and of the audio track, the caller's FPSCR and FPU registers, and the refusals. It compares every byte and reports through the resident's `write`. Then it ends as a game ends: it writes over the top of memory, where the boot part and the loader's saved image lie, and reads the disc for some 20 seconds. Left alone it returns the number of failures, and the resident reads both back from the host to give the loader back. A SIGTERM to kos-tool during those reads ends it from inside a read instead. On 2026-12-14 both ways gave the loader back on the console, and so did SA1's port (AICAflow build), ended by SIGTERM 45 s and 326 s into its attract loop, with no restart between the runs. It passed every check on the console on 2026-12-09 (34 passed, 0 failed):

   ```sh
   make -C client/dreamcast resident examples && make -C host
   cp client/dreamcast/build/examples/gd-resident-test.elf /tmp/
   host/build/kos-tool -t 10.0.0.183 -x /tmp/gd-resident-test.elf \
       -i client/dreamcast/build/examples/gd-resident-test/disc.gdi
   ```
3. SA2's port, from the disc's own `1ST_READ.BIN`. Take it out of the GDI rather than from `build/dc/`: the overlays on the disc are linked against the main program they were built with, so a newer `1ST_READ.BIN` crashes in the first overlay it starts. On 2026-12-08 it ran through the SEGA logo and the title screen into the City Escape demo, with 491 reads in 99 s. Its run ends with a console restart (PixelFX).

   ```sh
   host/build/kos-tool -t 10.0.0.183 -a 0x8c010000 -x /tmp/1ST_READ.BIN -i ".../build/dc/disc/<name>.gdi"
   ```

To debug a run, `KOSTOOL_GD_TRACE=1` has the resident report each request, the end of each read, the first call of each other function, and each BBA revival on the host's console. `KOSTOOL_CDFS_TRACE=1` has the host log each image request with its time, and each network packet with its command and sequence number.
