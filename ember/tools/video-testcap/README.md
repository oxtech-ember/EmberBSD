# Test buffer lifetime of video(4) in an EmberBSD VM

`videotestcap` is a capture driver without hardware. `video-lifetime` is the
guest program. Together they check how `sys/dev/video.c` owns its buffers:
REQBUFS with queued buffers, mappings that outlive the file or the device,
two files on one device, `close` and detach with a sleeping thread.

Build the module from this directory for the kernel that you test. Compile
`video-lifetime.c` for the guest with `-lpthread`. In the guest:

```sh
modload ./videotestcap.kmod
./video-lifetime -m ./videotestcap.kmod
```

Name cases after the options to run only those cases. The `detach` case
needs `-m` and securelevel below 1, because it unloads the module.

Use a kernel with `KASAN`, `DIAGNOSTIC` and `LOCKDEBUG`. Most lifetime errors
show only as a kASan report, so count the reports in `dmesg` after the run.
The `format` and `race` cases are stress cases. They pass when the kernel
reports nothing.

A kASan kernel has more symbols than `KSYMS_MAX_ID` in
`sys/kern/kern_ksyms.c` allows. `ksyms` then drops symbols and modload fails
with unresolved names. Raise `KSYMS_MAX_ID` in the private test build. The
limit applies with and without `KDTRACE_HOOKS`.

The test uses a fake driver. It does not check `uvideo` or other hardware
drivers.
