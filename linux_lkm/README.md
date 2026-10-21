# Building the HiveFS kernel module

Build against the running kernel, or select another installed header tree:

```sh
make -C linux_lkm
make -C linux_lkm KDIR=/path/to/kernel/build
make -C linux_lkm W=1 KCFLAGS=-Werror
bash linux_lkm/tests/run_tests.sh
```

The Makefile selects the compiler named in the target kernel configuration
when that executable is installed. Explicit `CC=...` overrides are respected.
The module uses the kernel's filesystem-context mount API (`init_fs_context`
and `get_tree_bdev`), retaining `cache`, `volume=`, `remote=`, `io_wait=` and
legacy bare numeric volume options. Invalid parameters are rejected.
See the [kernel mount API documentation](https://docs.kernel.org/filesystems/mount_api.html).

The supplied headers for 7.0.0-34-generic expect pahole 1.25. The Makefile
uses the globally installed `pahole` executable from `PATH` (provided by the
`pahole`/`dwarves` packages). An explicit `PAHOLE=/path/to/pahole` override
is also supported.

Kbuild may report `Skipping BTF generation ... due to unavailability of
vmlinux` with header-only installations. This does not prevent generation of
`hivefs.ko`; full module BTF requires the matching kernel's vmlinux build artifact.

# Validation and current format limitation

The module was built for 7.0.0-34-generic with `W=1 KCFLAGS=-Werror`, and
`modinfo` confirms its target-kernel vermagic. It has not been loaded or mounted
on the running host. The directory tests compile the production iterator with
small mocked kernel dependencies and exercise bounds, partial userspace buffers,
directory holes, malformed names and I/O failures under ASan and UBSan.

**A successful build does not yet make the current disk/IPC format usable.**
The configured 128 block fingerprints make `struct hifs_inode` 5,512 bytes,
but the disk code stores each inode in one 4,096-byte block. The inode IPC
message is 5,496 bytes, but `hifs_data_frame.data` holds 5,120 bytes. Previously,
these paths could overrun memory or enqueue a command whose data cannot be sent.
The module now rejects these layouts with `-EOPNOTSUPP` (disk) or `-EMSGSIZE`
(IPC), before writing mount metadata or enqueueing the inode command.

The shared layouts and fingerprint count have deliberately not been changed.
A coordinated format revision must address disk serialization, capacity and
userspace consumers before mounting this configuration. Kernel runtime fields
also must not be treated as part of a userspace on-disk inode. Existing cache
images have not been rewritten or recreated.

The fixes also cover failed-mount resource ownership, delayed-work initialization,
VFS inode freeing, null private-inode access, inode-table byte/block addressing,
bounded directory scans, directory-iteration resumption, and references retained
past buffer release. Unimplemented rmdir now returns `-EOPNOTSUPP` rather than
claiming to have removed an entry.
