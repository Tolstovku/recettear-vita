/* vita-elf-create appends imports and module metadata to the executable
   segment. Reserve virtual address space before the writable segment. */
SECTIONS { . = . + 0x2000; }
INSERT AFTER .ARM.exidx;
