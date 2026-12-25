| SH-engine DMA queue run for the Mega CD disc (SH2, SH3, SHK; relocate.py --blob or included,
| linked at its address). The game's Process_DMA_Queue is patched to jump here.
| --defsym QBASE / QEND: the queue's low word address and end slot (SH2 $DC00/$DCFC, SH3 $FB00/$FBFC);
| ART2LO-ART2HI, ART3LO-ART3HI: the cartridge ranges of the art copied to program-RAM banks 2 and 3 (an
| unused one: 1, 1). Each source moves to where the main CPU sees it on the disc: that art is read through the
| $020000 window with its bank selected - the games build those sources from offsets, so they arrive as
| cartridge addresses (a DMA from them reads the BIOS ROM's mirror), or as the virtual $0A0000/$0E0000 where a
| reference was relocated. A source in Word RAM ($200000-$23FFFF) reaches the VDP one word late (the first
| word written is stale): it starts 2 bytes on and its first word is written by hand after. Anything else is
| sent as queued; bank 1 is selected again at the end.
| Registers: the fast paths use d0, a1, a5 alone - what the game's own run clobbers - and only the general path
| saves the others (each call had saved seven: with the rest, SH3's title reached its 9 KB transfer half a line
| late, 46 bytes more fell in the display at 9 a line and a frame was lost: the VBlank counter one ahead).
	.text
	.globl	dmaqueue
dmaqueue:
	lea	0xC00004, %a5
	movea.w	#QBASE, %a1                     | $FFxxxx, as the original's .w
1:	tst.w	(%a1)
	beq.w	9f
| a source in work RAM ($FF0000-$FFFFFF: $97 = $7F, decompressed art, the palettes, the sprite and scroll tables -
| most of a frame's entries) needs no moving: sent as queued, as the cartridge's own run does. Through the general
| path below (the range lists, a wait) each cost 1-2 lines of VBlank: SHK's title then started its last 4 KB from
| RAM 7 lines into the display, where the VDP moves 18 bytes a line, not 200, and lost a frame (the disc's VBlank
| counter 1 ahead from there - a different random seed in the level)
	move.b	9(%a1), %d0
	andi.b	#0x7F, %d0
	cmpi.b	#0x7F, %d0
	bne.s	14f
	move.w	(%a1)+, (%a5)
	move.w	(%a1)+, (%a5)
	move.w	(%a1)+, (%a5)
	move.w	(%a1)+, (%a5)
	move.w	(%a1)+, (%a5)
	move.w	(%a1)+, (%a5)
	move.w	(%a1)+, (%a5)
	cmpa.w	#QEND, %a1
	bne.s	1b
	bra.w	9f
14:
| fast path (SH3, SHK: their art ranges are whole 128 KB blocks): a source in one is the same offset in the
| $020000 window - only its $97 byte changes - as cheap as the cartridge's own run (VBlank has no time to spare:
| Angel Island 1 lost a frame to the general path)
	.if	((ART2LO & 0x1FFFF) == 0) && (ART2HI - ART2LO == 0x20000)
	.ifndef	NOVIRT                          | a relocated reference: the virtual $0A0000 / $0E0000, the
	cmpi.b	#0x05, %d0                      |  same offsets in the bank (NOVIRT: none - SHK's own $0BA100)
	beq.s	15f
	.endif
	cmpi.b	#ART2LO >> 17, %d0
	bne.s	10f
15:	move.b	#0x80, 0xA12003
	bra.s	12f
10:
	.if	((ART3LO & 0x1FFFF) == 0) && (ART3HI - ART3LO == 0x20000)
	.ifndef	NOVIRT
	cmpi.b	#0x07, %d0
	beq.s	17f
	.endif
	cmpi.b	#ART3LO >> 17, %d0
	bne.s	11f
17:	move.b	#0xC0, 0xA12003
	.else
	bra.s	11f
	.endif
12:	move.w	(%a1)+, (%a5)                   | length, source low and mid as queued
	move.w	(%a1)+, (%a5)
	move.w	(%a1)+, (%a5)
	move.w	(%a1)+, (%a5)
	move.w	(%a1)+, %d0                     | $97: the window's block ($020000 >> 17 = 1)
	move.b	#1, %d0
	move.w	%d0, (%a5)
	move.w	(%a1)+, (%a5)                   | the command: starts the transfer
	move.w	(%a1)+, (%a5)
13:	move.w	(%a5), %d0
	btst	#1, %d0
	bne.s	13b
	cmpa.w	#QEND, %a1
	bne.w	1b
	bra.w	9f
11:
	.endif
	movem.l	%d1-%d6/%a2, -(%sp)             | the general path's registers
	moveq	#0, %d1                         | the source's byte address, from $97/$96/$95
	move.b	9(%a1), %d1
	andi.b	#0x7F, %d1
	lsl.l	#8, %d1
	move.b	7(%a1), %d1
	lsl.l	#8, %d1
	move.b	5(%a1), %d1
	add.l	%d1, %d1
	moveq	#0x40, %d2                      | bank 1
	moveq	#0, %d4                         | no Word-RAM fix
	lea	ranges(%pc), %a2
2:	move.l	(%a2)+, %d3                     | low bound (0: end of the list)
	beq.s	7f
	move.l	(%a2)+, %d5                     | high bound
	move.w	(%a2)+, %d6                     | bank, or 0 for Word RAM
	cmp.l	%d3, %d1
	blo.s	2b
	cmp.l	%d5, %d1
	bhs.s	2b
	tst.w	%d6
	beq.s	3f
	sub.l	%d3, %d1                        | into the $020000 window
	addi.l	#0x20000, %d1
	move.b	%d6, %d2
	bra.s	5f
3:	movea.l	%d1, %a2                        | Word RAM: the first word, by hand after
	addq.l	#2, %d1
	moveq	#1, %d4
	bra.s	5f
| moved: cartridge ranges this image holds elsewhere (relocated data the game DMAs from an address it builds as
| base + offset, so the queue gets the cartridge's: SHK's $172B00 art, in Word RAM on the disc - from $172E86 the
| VDP read the program RAM's mirror and Knuckles' slide frames were noise). LO, HI, NEW: into Word RAM or the
| $020000 window (bank 1), or art kept in bank 2 or 3 by its virtual address ($0A0000-$0BFFFF, $0E0000-$0FFFFF: SH3K' $383700 art at $0F9A00 - sent as it was, Knuckles in Angel Island 1's opening was noise)
7:	lea	moved(%pc), %a2
8:	move.l	(%a2)+, %d3
	beq.s	5f
	move.l	(%a2)+, %d5
	move.l	(%a2)+, %d6
	cmp.l	%d3, %d1
	blo.s	8b
	cmp.l	%d5, %d1
	bhs.s	8b
	sub.l	%d3, %d1
	add.l	%d6, %d1
	cmpi.l	#0x200000, %d1
	bhs.s	3b
	.ifdef	MOVED                           | (no list, nothing to move: SH2's helpers have no room for it)
	cmpi.l	#0x0A0000, %d1
	blo.s	5f
	move.b	#0x80, %d2
	subi.l	#0x080000, %d1                  | bank 2: into the window
	cmpi.l	#0x040000, %d1
	blo.s	5f
	move.b	#0xC0, %d2
	subi.l	#0x040000, %d1                  | bank 3
	.endif
5:	move.b	%d2, 0xA12003
	move.w	(%a1)+, (%a5)                   | length
	move.w	(%a1)+, (%a5)
	lsr.l	#1, %d1
	move.w	#0x9500, %d3
	move.b	%d1, %d3
	move.w	%d3, (%a5)
	lsr.l	#8, %d1
	move.w	#0x9600, %d3
	move.b	%d1, %d3
	move.w	%d3, (%a5)
	lsr.l	#8, %d1
	move.w	4(%a1), %d3                     | $97: its mode bit kept
	andi.w	#0xFF80, %d3
	andi.b	#0x7F, %d1
	or.b	%d1, %d3
	move.w	%d3, (%a5)
	lea	6(%a1), %a1
	move.w	(%a1)+, %d5                     | the command: starts the transfer
	move.w	(%a1)+, %d6
	move.w	%d5, (%a5)
	move.w	%d6, (%a5)
4:	move.w	(%a5), %d3                      | wait for the transfer to finish (DMA busy, status
	btst	#1, %d3                         |  bit 1) before the bank changes: an emulator may
	bne.s	4b                              |  read a long transfer's source over several lines
	tst.w	%d4
	beq.s	6f
	andi.w	#0xFF7F, %d6                    | the same address, a plain write: the first word
	move.w	%d5, (%a5)
	move.w	%d6, (%a5)
	move.w	(%a2), -4(%a5)
6:	movem.l	(%sp)+, %d1-%d6/%a2
	cmpa.w	#QEND, %a1
	bne.w	1b
9:	move.b	#0x40, 0xA12003
	move.w	#0, 0xFFFF0000 + QBASE
	move.l	#0xFFFF0000 + QBASE, 0xFFFF0000 + QEND
	rts
ranges:                                         | (an aligned bank's sources, its virtual ones too, are the fast path's)
	.if	!(((ART2LO & 0x1FFFF) == 0) && (ART2HI - ART2LO == 0x20000))
	.long	ART2LO, ART2HI
	.word	0x80                            | the art in bank 2 (cartridge addresses)
	.ifndef	NOVIRT                          | --defsym NOVIRT=1: references to the art keep their cartridge
	.long	0x0A0000, 0x0C0000              |  addresses (relocate.py --keep), so a source here is the moved
	.word	0x80                            |  list's (SHK's $0BA100 data), not bank 2 - the same, relocated references
	.endif
	.endif
	.if	!(((ART3LO & 0x1FFFF) == 0) && (ART3HI - ART3LO == 0x20000))
	.long	ART3LO, ART3HI
	.word	0xC0                            | the art in bank 3
	.ifndef	NOVIRT
	.long	0x0E0000, 0x100000
	.word	0xC0
	.endif
	.endif
	.long	0x200000, 0x240000
	.word	0                               | Word RAM
	.long	0
moved:
	.ifdef	MOVED
	.include "dq_moved.s"                   | the build's list (-I its folder)
	.endif
	.long	0
