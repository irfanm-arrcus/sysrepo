# Upgrade Guide

This document describes breaking changes and upgrade procedures for major sysrepo updates.

---

## Upgrading to SHM Version 25 (Unreleased)

### Breaking Changes

**SHM (Shared Memory) Version: 23 → 25**

This release introduces breaking changes to the shared memory structures used by sysrepo. The SHM version has been bumped from 23 to 25 to reflect these incompatible changes.

#### What Changed

1. **Session Context Extension** (`src/common_types.h`)
   ```c
   struct sr_session_ctx_s {
       ...
       struct timespec oper_edit_ts;   // NEW: Oper edit cycle start time
   };
   ```

2. **Module Shared Memory Extension** (`src/shm_types.h`)
   ```c
   typedef struct {
       ...
       struct timespec oper_push_ts;   // NEW: Last operational push timestamp
   };
   ```

These changes enable accurate observation timestamp tracking for YANG-Push notifications.

### Impact

- **Cannot mix old and new binaries:** All sysrepo processes must be upgraded simultaneously
- **Requires full restart:** Running processes using old SHM format must be stopped before upgrade
- **Persistent data unaffected:** Configuration datastores (startup, running, candidate) are not impacted

### Upgrade Procedure

#### Step 1: Stop All Sysrepo Processes

```bash
# Stop applications using sysrepo
systemctl stop netopeer2-server
systemctl stop sysrepo-plugind

# Or manually kill all sysrepo clients
pkill -f sysrepo
```

#### Step 2: Clean Shared Memory

```bash
# Remove old SHM files (they will be incompatible)
rm -f /dev/shm/sr_*
```

**⚠️ Warning:** Do NOT remove persistent datastore files in `/etc/sysrepo/data/` or your configured repository path. Only clean `/dev/shm/sr_*` files.

#### Step 3: Upgrade Sysrepo

```bash
# Using package manager
apt-get update && apt-get install sysrepo

# Or from source
cd /path/to/sysrepo
git pull
mkdir -p build && cd build
cmake ..
make -j$(nproc)
sudo make install
sudo ldconfig
```

#### Step 4: Verify SHM Version

```bash
# Check installed version
sysrepoctl -v

# The output should show the new SHM version
```

#### Step 5: Restart Services

```bash
systemctl start sysrepo-plugind
systemctl start netopeer2-server

# Or start your custom applications
```

#### Step 6: Verify Operation

```bash
# List installed modules
sysrepoctl -l

# Check if processes are using new SHM
ls -lh /dev/shm/sr_*

# Test a simple operation
sysrepocfg --export --format=json
```

### Rollback Procedure

If you need to rollback to the previous version:

1. Stop all new sysrepo processes
2. Clean shared memory: `rm -f /dev/shm/sr_*`
3. Reinstall the old sysrepo version
4. Restart services

**Note:** Your persistent configuration data is preserved and will work with the old version.

### Troubleshooting

#### Error: "Main SHM is not compatible"

```
[ERR]: Main SHM is not compatible (version mismatch)
```

**Cause:** Mixing old and new binaries, or leftover SHM from old version.

**Solution:**
```bash
# Stop all processes
pkill -f sysrepo

# Clean SHM
rm -f /dev/shm/sr_*

# Restart with new binaries only
```

#### Error: "Failed to open main SHM"

**Cause:** Permissions issue or SHM not initialized.

**Solution:**
```bash
# Check permissions
ls -l /dev/shm/sr_*

# If missing, run any sysrepo command to initialize
sysrepoctl -l
```

#### Services won't start after upgrade

**Solution:**
```bash
# Check system logs
journalctl -u sysrepo-plugind -n 50
journalctl -u netopeer2-server -n 50

# Verify shared memory is clean
ls -lh /dev/shm/sr_*

# Try manual start for debugging
sysrepo-plugind -d -v 4
```

---

## New Features in This Release

### YANG-Push Enhancements

#### 1. Enable Notification Envelope

The new `ietf-yp-notification` module adds optional envelope support for YANG-Push notifications.

**Installation:**
```bash
sysrepoctl -i /path/to/yang-push-modules/ietf-yp-notification@2025-12-24.yang \
           -e hostname-sequence-number
```

**Configuration:**
```bash
# Enable envelope for all YANG-Push subscriptions
sysrepocfg --edit --format=xml --datastore=running << EOF
<subscriptions xmlns="urn:ietf:params:xml:ns:yang:ietf-subscribed-notifications">
  <enable-notification-envelope xmlns="urn:ietf:params:xml:ns:yang:ietf-yp-notification">true</enable-notification-envelope>
</subscriptions>
EOF

# Verify
sysrepocfg --export --format=xml --xpath /ietf-subscribed-notifications:subscriptions
```

When enabled, notifications are wrapped in an envelope with:
- `event-time` - when the notification was sent
- `hostname` - system hostname
- `sequence-number` - global counter (1 to 4,294,967,295)
- `contents` - the original notification as anydata

#### 2. Observation Timestamps

The `ietf-yp-observation` module adds accurate timestamps to YANG-Push notifications.

**Installation:**
```bash
sysrepoctl -i /path/to/yang-push-modules/ietf-yp-observation@2025-12-24.yang
```

**What it provides:**
- `timestamp` leaf on every push-update/push-change-update
- `point-in-time` enumeration indicating observation context:
  - `current-accounting` - periodic notifications
  - `initial-state` - on-change sync-on-start
  - `state-changed` - on-change updates

**No configuration needed** - automatically active when module is installed.

#### 3. External YangLib Data File

Load custom ietf-yang-library data from a file instead of auto-generation.

**Usage:**
```bash
# Create the file in your repository path
cat > ${REPO_PATH}/ietf-yang-library-data.xml << EOF
<yang-library xmlns="urn:ietf:params:xml:ns:yang:ietf-yang-library">
  <module-set>
    <name>custom-set</name>
    <!-- your custom yang-library data -->
  </module-set>
</yang-library>
EOF
```

If the file exists, sysrepo loads it; otherwise, falls back to auto-generation.

---

## Compatibility Matrix

| Component | Old Version | New Version | Compatible? |
|-----------|-------------|-------------|-------------|
| SHM Format | 23 | 25 | ❌ No |
| Datastore Files | - | - | ✅ Yes |
| Client Library API | - | - | ✅ Yes |
| YANG Modules | - | - | ✅ Yes |

---

## Getting Help

- Documentation: https://www.sysrepo.org/
- Issues: https://github.com/sysrepo/sysrepo/issues
- Mailing list: sysrepo@googlegroups.com
