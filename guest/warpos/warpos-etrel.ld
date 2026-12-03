/* The layout of the WarpOS link: a relocatable ELF (ld -r) for elf2warpos (or
 * Elf2Exe2) to turn into a WarpOS hunk executable. Every section at 0, _start
 * at the start of .text (startupwos.o is linked first). Built without
 * exceptions: the unwind and exception tables go (their R_PPC_REL32
 * relocations are refused by the converter), as do the notes it cannot place.
 *
 * .dtors: startupwos.o's _exit walks __dtrslist up to end.o's terminating 0,
 * so end.o's entry must be the last. A file whose destructor must run after
 * every other one (a custom heap that frees everything) goes just before it:
 * add it to both EXCLUDE_FILE lists and as its own line, as civctp2 does with
 * amiga_malloc.o. */
ENTRY(_start)

SECTIONS
{
  .text 0 : { _start = .; *(.text .text.* .gnu.linkonce.t.*) }
  .init 0 : { *(.init .init.*) }
  .fini 0 : { *(.fini .fini.*) }
  .rodata 0 : { *(.rodata .rodata.* .gnu.linkonce.r.*) }
  .ctors 0 : { __ctrslist = .; *(.ctors .ctors.*) }
  .dtors 0 : { __dtrslist = .;
               *(EXCLUDE_FILE(*end.o) .dtors EXCLUDE_FILE(*end.o) .dtors.*)
               *end.o(.dtors .dtors.*) }
  .data 0 : { *(.data .data.* .gnu.linkonce.d.*) }
  .sdata 0 : { *(.sdata .sdata.* .gnu.linkonce.s.*) }
  .sbss 0 (NOLOAD) : { *(.sbss .sbss.* .gnu.linkonce.sb.*) *(.scommon) }
  .bss 0 (NOLOAD) : { *(.bss .bss.* .gnu.linkonce.b.*) *(COMMON) }
  /DISCARD/ : {
    *(.eh_frame .eh_frame.*)
    *(.gcc_except_table .gcc_except_table.*)
    *(.comment .comment.*)
    *(.gnu.attributes)
    *(.note.GNU-stack)
  }
}
