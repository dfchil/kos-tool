! client/dreamcast/resident/vector.S - the GD resident's GD-ROM vector
!
! 0x8c0000bc holds gdr_gd_vector once the resident runs. Callers pass the
! function in R7 (0-10) and its arguments in R4-R6, as to the boot ROM.
! The resident's C expects FPSCR 0x40000 (single precision, SZ 0; its copies
! flip SZ with fschg), so the vector saves the caller's FPSCR and restores
! it. It keeps MACH and MACL too, which the Renesas ABI preserves across
! calls and GCC does not. The header's write goes through the same wrapper.

#define GD_RESIDENT_LD
#include <kosload/gd_resident.h>

! The header at GD_RESIDENT_LOW: gd_resident_header_t.
	.section .text.resident_header, "ax"
	.global _gdr_header
_gdr_header:
	.long	GD_RESIDENT_MAGIC
	.long	GD_RESIDENT_VERSION
	.long	_gdr_gd_vector
	.long	_gdr_write
	.long	_gdr_quit

	.section .text, "ax"
	.global _gdr_gd_vector
	.global _gdr_returned
	.global _gdr_write
	.global _gdr_quit
	.global _gdr_exit
	.global _gdr_cache_drop

_gdr_gd_vector:
	mov	r7, r0
	mov	#10, r1
	cmp/hs	r0, r1		! function <= 10?
	bf	8f
	sts.l	pr, @-r15
	sts.l	mach, @-r15
	sts.l	macl, @-r15
	sts.l	fpscr, @-r15
	mov.l	fpscr_k, r1
	lds	r1, fpscr
	mov.l	table_k, r1
	shll2	r0
	mov.l	@(r0, r1), r0
! The resident's copies move data through FR0-FR7 of bank 0, which FPSCR
! 0x40000 selects. A caller that runs with FPSCR.FR set keeps its back bank
! there (a game's current matrix), and the boot ROM's GD functions leave every
! FPU register alone. So keep them.
9:	fmov.s	fr0, @-r15
	fmov.s	fr1, @-r15
	fmov.s	fr2, @-r15
	fmov.s	fr3, @-r15
	fmov.s	fr4, @-r15
	fmov.s	fr5, @-r15
	fmov.s	fr6, @-r15
	fmov.s	fr7, @-r15
	jsr	@r0
	 nop
	fmov.s	@r15+, fr7
	fmov.s	@r15+, fr6
	fmov.s	@r15+, fr5
	fmov.s	@r15+, fr4
	fmov.s	@r15+, fr3
	fmov.s	@r15+, fr2
	fmov.s	@r15+, fr1
	fmov.s	@r15+, fr0
	lds.l	@r15+, fpscr
	lds.l	@r15+, macl
	lds.l	@r15+, mach
	lds.l	@r15+, pr
	rts
	 nop
8:	rts
	 mov	#-1, r0

! int gdr_write(int fd, const void *buf, unsigned int count): the loader's
! write syscall, to the host's console.
_gdr_write:
	sts.l	pr, @-r15
	sts.l	mach, @-r15
	sts.l	macl, @-r15
	sts.l	fpscr, @-r15
	mov.l	fpscr_k, r1
	lds	r1, fpscr
	mov.l	write_k, r0
	bra	9b
	 nop

! The program returned: its result is in R0.
_gdr_returned:
	mov	r0, r4
! void gdr_quit(int code): the header's exit, from the program.
_gdr_quit:
	mov.l	fpscr_k, r1
	lds	r1, fpscr
! void gdr_exit(int code): the resident's own exit, from its C too. Nothing
! returns from here, so it leaves the caller's stack, which may be a game's
! own anywhere in memory, for one the exit can count on: no interrupt, and
! clear of the areas the exit fills again from the host.
_gdr_exit:
	stc	sr, r0
	or	#0xf0, r0
	ldc	r0, sr
	mov.l	exit_stack_k, r15
	mov.l	exit_k, r1
	jmp	@r1
	 nop

! void gdr_cache_drop(uint32_t start, uint32_t end)
! Invalidate the operand cache's lines for [start, end) without writing
! them back: what the program left there must not land on data put in
! memory through P2 afterwards.
_gdr_cache_drop:
	mov	#-32, r0
	and	r0, r4
7:	ocbi	@r4
	add	#32, r4
	cmp/hs	r5, r4
	bf	7b
	rts
	 nop

	.align 2
fpscr_k:
	.long	0x40000
exit_k:
	.long	_gdr_exit_c
exit_stack_k:
	.long	GD_RESIDENT_EXIT_STACK
write_k:
	.long	_gdr_write_c
table_k:
	.long	table
table:
	.long	_gd_req_cmd		!  0
	.long	_gd_get_cmd_stat	!  1
	.long	_gd_exec_server		!  2
	.long	_gd_init_system		!  3
	.long	_gd_get_drv_stat	!  4
	.long	_gd_g1_dma_end		!  5
	.long	_gd_req_dma_trans	!  6
	.long	_gd_check_dma_trans	!  7
	.long	_gd_read_abort		!  8
	.long	_gd_reset		!  9
	.long	_gd_change_data_type	! 10
