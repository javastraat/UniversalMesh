/* Linker script for the SenseCAP Solar P1 (Pro) with SoftDevice S140 7.3.0. From MeshCore boards/nrf52840_s140_v7.ld
 * (MIT, Scott Powell / rippleradios.com). The app runs from 0x27000 up to 0xD4000 (708 608 B): the P1 bootloader silently
 * refuses an image over its own limit (798 720 B), and 0xD4000-0xED000 stays free for a second file system; InternalFS
 * keeps its place at 0xED000-0xF4000, the bootloader follows. Never change this layout on boards in the field: the file
 * systems would move. */

SEARCH_DIR(.)
GROUP(-lgcc -lc -lnosys)

MEMORY
{
  FLASH (rx)     : ORIGIN = 0x27000, LENGTH = 0xD4000 - 0x27000

  /* SRAM required by Softdevice depend on
   * - Attribute Table Size (Number of Services and Characteristics)
   * - Vendor UUID count
   * - Max ATT MTU
   * - Concurrent connection peripheral + central + secure links
   * - Event Len, HVN queue, Write CMD queue
   */ 
  RAM (rwx) :  ORIGIN = 0x20006000, LENGTH = 0x20040000 - 0x20006000
}

SECTIONS
{
  . = ALIGN(4);
  .svc_data :
  {
    PROVIDE(__start_svc_data = .);
    KEEP(*(.svc_data))
    PROVIDE(__stop_svc_data = .);
  } > RAM
  
  .fs_data :
  {
    PROVIDE(__start_fs_data = .);
    KEEP(*(.fs_data))
    PROVIDE(__stop_fs_data = .);
  } > RAM
} INSERT AFTER .data;

INCLUDE "nrf52_common.ld"
