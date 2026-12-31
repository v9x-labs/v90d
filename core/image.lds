/* Where the modem lies in the daemon: the library and the line half of a
 * call (../dce/dce_line.c) in two parts of their own at fixed addresses, so
 * that the second processor core can run the same copy at the same
 * addresses. .modem_hot is what runs all the time: the functions of the
 * modem that hot.py has put on its list, hot.lds. For that core it is
 * one section of 1 MB that lies in its instruction memory of 272 KB, whose
 * first 2 KB are the core's own vectors and start code. .modem_cold is the
 * rest with all constants. Added to the linker's own script. */
SECTIONS
{
  .modem_hot 0x01000000 : {
    KEEP(*(.core_start))
    ASSERT(. <= 0x800, "the second core's start code is larger than 2 KB");
    . = 0x800;
    *core/core.o(.text .text.*)
    *dce_line*.o(.text .text.*)
    *libgcc.a:*(.text .text.*)
    *libc.a:memcpy.o*(.text .text.*) *libc.a:_memcpy.o*(.text .text.*) *libc.a:memmove.o*(.text .text.*) *libc.a:memset.o*(.text .text.*)
    *libc.a:memcmp.o*(.text .text.*) *libc.a:strcmp.o*(.text .text.*)
    core_listed = .;
    INCLUDE hot.lds
    core_hot_end = ALIGN(4);
    . = ALIGN(4096);
  }
  ASSERT(core_hot_end > core_listed, "no function of libv90modem is in the hot part (hot.py)")
  ASSERT(SIZEOF(.modem_hot) <= 0x44000, "the hot code is larger than the second core's instruction memory")
  .modem_cold 0x01100000 (READONLY) : {
    /* the tables read for every sample, together: the first pages of this
     * part go to the core's data memory (CORE_TABLES in xchg.h) */
    *libv90modem-fax*.a:*(.rodata.sintab .rodata.v34_* .rodata.v34mod_* .rodata.fixdiv_tab .rodata.rcp .rodata.rcp_m
        .rodata.v90_octet_lin .rodata.fcs16_tab .rodata.fcs32_tab .rodata.pcmtx_interp)
    ASSERT(. <= 0x7000, "more tables than CORE_TABLES pages");
    . = 0x7000;
    *libv90modem-fax*.a:*(.text .text.* .rodata .rodata.* .data.rel.ro .data.rel.ro.*)
    *core/core.o(.rodata .rodata.* .data.rel.ro .data.rel.ro.*)
    *dce_line*.o(.rodata .rodata.* .data.rel.ro .data.rel.ro.*)
    /* the library reads the addresses of its public functions and tables from here */
    *(.got .got.plt .igot .igot.plt)
    . = ALIGN(4096);
    core_cold_end = .;
  }
}
INSERT AFTER .eh_frame;
