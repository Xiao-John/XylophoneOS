# F11 static execution-domain slice

Build `137476b92af370c9`, implementation commit `8eb149d0b709c896ac4ddcf914c0e5d85e53d905`.
`report.json` binds source, ISO, SDK, tools and probe ELFs; `serial.txt.gz` is the guest output.
Twelve guest cases pass, including 100 create/exit rounds. Free pages/tasks/completions
return to 129464/3/1. The full-broker test runs another broker before revoking the eight bindings.
Three exact probe ELFs also exit zero on Linux; their receipts are in `linux_reference.json`.

QEMU TCG, qemu64 + rdrand, one CPU, 512 MiB, temporary 512 MiB logical FAT32 disk.
The input guest disk is deleted after the test. No container was used.
This is a single-thread, resident-low-window static subset. Dynamic loading, 4 MiB Linux
addresses, TLS setup, clone/exec/signals, shared/COW/pager combinations, SMP and WeChat
are not qualified here. Host table and second-ISA compile checks are reported separately.
