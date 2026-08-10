savedcmd_hivefs.o := ld -m elf_x86_64 -z noexecstack --no-warn-rwx-segments   -r -o hivefs.o @hivefs.mod 
