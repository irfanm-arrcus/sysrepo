# Sysrepo Crash Analysis: SIGSEGV in srsn_yp_ntf_update_send

## Overview
The `yangpushd` daemon crashes with a segmentation fault (SIGSEGV) during the execution of periodic YANG-Push updates. The crash occurs within the `libsysrepo.so` library in a background timer thread.

## Crash Details
- **Binary**: `/usr/lib/arcos/yangpushd.bin`
- **Signal**: SIGSEGV (11)
- **Location**: `sn_yang_push.c:124` in function `srsn_yp_ntf_update_send`
- **Thread**: Background timer thread (`srsn_timer_thread`)

## Stack Trace (GDB)
```text
#0  0x00007ffff7f80970 in srsn_yp_ntf_update_send (sub=0x7fff8c001de0, pit=SRSN_YP_PIT_CURRENT_ACCOUNTING) at /scratch/code/sysrepo/src/utils/sn_yang_push.c:124
        shm_mod = 0xffffffffac205498
        ly_mod = 0x6ad5eb7fe8b8
        plugin_name = 0x0
        modif_ok = 0
        mod_shm = 0x7fffac1df000
        module_name = 0x7fff96ffc940 "arcos-process"
        ds_handle = 0x0
        err_info = 0x0
        sr_sess = 0x7fff88000b90
        ly_ntf = 0x7fff88002d90
        ts = {tv_sec = 140735542206200, tv_nsec = 140737345370780}
        data = 0x0
        obs_mod = 0x7fff96ffcaa0
        buf = "1\000\000 \037\000\214\377\177\000"
        ts_str = 0x0
        r = 0
#1  0x00007ffff7f80bd2 in srsn_yp_update_timer_cb (arg=0x7fff8c001de0, UNUSED_freed=0x7fff96ffca9c) at /scratch/code/sysrepo/src/utils/sn_yang_push.c:177
#2  0x00007ffff7f7eae4 in srsn_timer_thread (arg=0x7fff8c001ef8) at /scratch/code/sysrepo/src/utils/sn_common.c:1237
```

## Source Code Analysis
The crash occurs at line 124 of `/scratch/code/sysrepo/src/utils/sn_yang_push.c`:

```c
123:     /* ietf-yp-observation: attach timestamp and point-in-time if module is loaded */
124:     obs_mod = ly_ctx_get_module_implemented(sr_yang_ctx.ly_ctx, "ietf-yp-observation");
```

### Problematic Access
The function `srsn_yp_ntf_update_send` is accessing the global libyang context `sr_yang_ctx.ly_ctx` directly from a background thread. In `sysrepo`, the global context is subject to change (e.g., during module installation/uninstallation) and its lifecycle is tied to the number of active connections.

Directly dereferencing `sr_yang_ctx.ly_ctx` without acquiring the context lock (`sr_acquire_context`) is unsafe, especially in a multi-threaded environment where the context might be Null, recompiled, or destroyed by another thread (e.g., during service restart or connection closing).

## Potential Root Causes
1. **Unsafe Context Access**: Background threads in `sysrepo` must use `sr_acquire_context(sub->conn)` to safely obtain and lock the context.
2. **Missing Modules**: If `ietf-yp-observation` or `ietf-yp-notification` are missing, the library behavior might be entering paths that were less tested or triggered the race condition more easily.
3. **Race during Connection Teardown**: If the connection is closing while the timer thread triggers, `sr_yang_ctx.ly_ctx` might already be NULL.

## Proposed Fix
Modify `srsn_yp_ntf_update_send` in `sysrepo` to safely acquire the context from `sub->conn` at the start of the function and release it at the end, and use that local context pointer instead of the global `sr_yang_ctx.ly_ctx`.

## Core File Location
The core file is located on the device at `172.17.0.3`. Systemd-coredump is active.
Last crash time: `Sat 2026-02-28 15:41:13 UTC`.
