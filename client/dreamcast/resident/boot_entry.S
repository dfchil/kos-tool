! client/dreamcast/resident/boot_entry.S - the GD resident's boot part
!
! Runs at GD_RESIDENT_STAGE, where kos-tool uploads the image and the loader
! starts it as a program. The parameter block follows the first branch.
! gdr_go starts the program, gdr_cache_sync makes copied code visible to
! the CPU, and gdr_restore copies the loader back and restarts it, as when
! any program returns.

#define GD_RESIDENT_LD
#include <kosload/gd_resident.h>

#define P2(a) ((a) + 0x20000000)

	.section .text.boot_entry, "ax"
	.global _gdr_start
	.global _gdr_params
	.global _gdr_go
	.global _gdr_cache_sync
	.global _gdr_restore

_gdr_start:
	bra	1f
	 nop

	.align 2
_gdr_params:			! gd_resident_params_t, which kos-tool fills in
	.long	0, 0, 0, 0

1:	mov.l	boot_main_k, r0
	jmp	@r0		! boot_main returns to the loader only on an early error
	 nop

	.align 2
boot_main_k:
	.long	_boot_main

! void gdr_go(uint32_t entry, void (*on_return)(void))
! Start the program as the loader's go.S does: its stack, VBR and FPSCR,
! clear registers, and PR = on_return. Its SR differs: go.S sets SR.BL,
! which a KOS program clears as it starts, but a Katana game never touches
! BL. set_imask changes only IMASK, so with BL set no interrupt would ever
! come. So the program starts as a game does from its disc: privileged, in
! register bank 1, with BL clear and every interrupt masked.
!
! A game counts on bank 1: SR.RB is set at reset, and a game shows that the
! boot ROM leaves it so. SA1's near clippers clear SR.RB as they start and
! set it as they end, whatever it was. Started in bank 0, the game came out
! of its first clipped model in bank 1, with R0-R7 that were not its own,
! and stopped there.
!
! R0-R7 change bank at the LDC, so the entry crosses it in R8, and both
! banks' R0-R7 are cleared.
_gdr_go:
	mov.l	go_stack_k, r15
	lds	r5, pr
	mov	r4, r8
	mov	#0, r1
	mov	r1, r2
	mov	r1, r3
	mov	r1, r4
	mov	r1, r5
	mov	r1, r6
	mov	r1, r7
	mov.l	go_sr_k, r0
	ldc	r0, sr		! bank 0's R0 keeps this SR value
	mov.l	go_vbr_k, r0
	ldc	r0, vbr
	mov.l	go_fpscr_k, r0
	lds	r0, fpscr
	mov	#0, r0
	mov	r0, r1
	mov	r0, r2
	mov	r0, r3
	mov	r0, r4
	mov	r0, r5
	mov	r0, r6
	mov	r0, r7
	mov	r0, r9
	mov	r0, r10
	mov	r0, r11
	mov	r0, r12
	mov	r0, r13
	mov	r0, r14
	jmp	@r8
	 mov	r0, r8

	.align 2
go_stack_k:
	.long	GD_RESIDENT_STACK
go_sr_k:
	.long	0x600000f0		! MD, RB, IMASK 15
go_vbr_k:
	.long	GD_RESIDENT_STACK
go_fpscr_k:
	.long	0x40000

! void gdr_cache_sync(uint32_t start, uint32_t end)
! Write the operand cache's lines for [start, end) back to memory, then
! invalidate the whole instruction cache (CCR.ICI), which only code in P2
! may do.
_gdr_cache_sync:
	mov	#-32, r0
	and	r0, r4
2:	ocbwb	@r4
	add	#32, r4
	cmp/hs	r5, r4
	bf	2b
	mova	3f, r0
	mov.l	sync_p2_k, r1
	or	r1, r0
	jmp	@r0
	 nop
	.align 2
3:	mov.l	sync_ccr_k, r0
	mov.l	@r0, r1
	mov.l	sync_ici_k, r2
	or	r2, r1
	mov.l	r1, @r0
	nop
	nop
	nop
	nop
	nop
	nop
	nop
	nop
	rts
	 nop

	.align 2
sync_p2_k:
	.long	0xa0000000
sync_ccr_k:
	.long	0xff00001c
sync_ici_k:
	.long	0x00000800

! void gdr_restore(void)
! Copy the saved loader back and jump to its entry. Uses no stack: the copy
! overwrites the one the caller had.
!
! First, from P2, both caches are invalidated and turned off (CCR 0x808, as
! the loader's dc_execute leaves them), discarding dirty lines unwritten.
! The program may have turned them on, and they hold the resident's code and
! data at the loader's addresses: the loader's start calls disable_cache
! through P1, so a stale instruction line there would run resident code, and
! a dirty operand line written back later would land in the restored loader.
! The rest then runs through P2, so no cache line takes part.
_gdr_restore:
	mova	5f, r0
	mov.l	restore_p2_k, r1
	or	r1, r0
	jmp	@r0
	 nop
	.align 2
5:	mov.l	restore_ccr_k, r0
	mov.l	restore_off_k, r1
	mov.l	r1, @r0
	nop
	nop
	nop
	nop
	nop
	nop
	nop
	nop
	mov.l	restore_from_k, r1
	mov.l	restore_to_k, r2
	mov.l	restore_words_k, r3
4:	mov.l	@r1+, r0
	mov.l	r0, @r2
	dt	r3
	bf/s	4b
	 add	#4, r2
	mov.l	restore_to_k, r0
	jmp	@r0
	 nop

	.align 2
restore_p2_k:
	.long	0xa0000000
restore_ccr_k:
	.long	0xff00001c
restore_off_k:
	.long	0x00000808		! ICI | OCI, both caches off
restore_from_k:
	.long	P2(GD_RESIDENT_SAVE)
restore_to_k:
	.long	P2(GD_RESIDENT_LOADER)
restore_words_k:
	.long	(GD_RESIDENT_LOADER_END - GD_RESIDENT_LOADER) / 4
