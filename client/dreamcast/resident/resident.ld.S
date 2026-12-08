/* client/dreamcast/resident/resident.ld.S - the GD resident's layout
 *
 * Preprocessed with GD_RESIDENT_LD defined, so its addresses come from
 * include/kosload/gd_resident.h.
 *
 * The whole image loads at GD_RESIDENT_STAGE: first the boot part, which
 * runs there, then the payload, which the boot part copies to its two
 * windows. The payload's text goes to the low window, except the BBA's and
 * the LAN adapter's drivers, which go with its rodata, data and bss to the
 * high window. A
 * window that overflows fails the link, and the link takes nothing it does
 * not name, so nothing in the resident can reach into the loader.
 */

#define GD_RESIDENT_LD
#include <kosload/gd_resident.h>

OUTPUT_FORMAT("elf32-shl", "elf32-shl", "elf32-shl")
OUTPUT_ARCH(sh)
ENTRY(_gdr_start)

MEMORY
{
  stage (rwx) : ORIGIN = GD_RESIDENT_STAGE, LENGTH = GD_RESIDENT_STAGE_SIZE
  low (rwx)   : ORIGIN = GD_RESIDENT_LOW, LENGTH = GD_RESIDENT_LOW_END - GD_RESIDENT_LOW
  high (rwx)  : ORIGIN = GD_RESIDENT_HIGH, LENGTH = GD_RESIDENT_HIGH_END - GD_RESIDENT_HIGH
}

SECTIONS
{
  /* The boot part: the entry and the parameter block first. It has no bss
   * of its own: it runs before the payload's bss is cleared. */
  .boot : {
    KEEP(*(.text.boot_entry))
    *boot*.o(.text .text.* .rodata .rodata.* .data .data.*)
    . = ALIGN(32);
  } > stage

  .low : {
    _gdr_low_start = .;
    KEEP(*(.text.resident_header))
    *(EXCLUDE_FILE(*rtl8139.o *lan_adapter.o) .text
      EXCLUDE_FILE(*rtl8139.o *lan_adapter.o) .text.*)
    . = ALIGN(32);
    _gdr_low_end = .;
  } > low AT> stage
  _gdr_low_load = LOADADDR(.low);

  .high : {
    _gdr_high_start = .;
    *(.text .text.*)
    *(.rodata .rodata.* .rodata1)
    *(.data .data.* .data1 .sdata .sdata.*)
    . = ALIGN(32);
    _gdr_high_end = .;
  } > high AT> stage
  _gdr_high_load = LOADADDR(.high);
  _gdr_image_end = LOADADDR(.high) + SIZEOF(.high);

  .bss (NOLOAD) : {
    _gdr_bss_start = .;
    *(.bss .bss.* .sbss .sbss.* COMMON)
    . = ALIGN(32);
    _gdr_bss_end = .;
  } > high

  /DISCARD/ : { *(.comment) *(.eh_frame) *(.note.*) }

  ASSERT(_gdr_image_end <= GD_RESIDENT_SAVE, "the resident's image runs into the loader's save area")
}
