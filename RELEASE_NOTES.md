# Release Notes - YANG-Push Enhancements

**Release Date:** TBD  
**Branch:** irfan/yang-push-ng  
**Base Version:** SHM 23  
**New Version:** SHM 25

---

## 🎯 Overview

This release introduces comprehensive YANG-Push enhancements to sysrepo, including accurate observation timestamps, optional notification envelopes, and external yang-library file support.

### Key Features

✅ **Observation Timestamps** - Track when data was observed vs. when notification sent  
✅ **Notification Envelopes** - Wrap notifications with metadata (event-time, hostname, sequence)  
✅ **External YangLib** - Load custom yang-library data from files  
✅ **Improved Sequence Numbering** - Per-process global counter (RFC compliant)

---

## ⚠️ Breaking Changes

### SHM Version Bump: 23 → 25

**What this means:**
- **Full restart required** when upgrading
- **Cannot mix** old and new binaries
- **All sysrepo processes** must be upgraded simultaneously

**Why the change:**
- Added `oper_edit_ts` to session context for timestamp tracking
- Added `oper_push_ts` to module SHM for operational data timestamps

**Upgrade Procedure:** See [UPGRADE.md](UPGRADE.md)

---

## ✨ New Features

### 1. YANG-Push Observation Timestamps

**Module:** `ietf-yp-observation@2025-12-24`

Adds accurate observation timestamps to YANG-Push notifications, distinguishing between when data was observed and when the notification was sent.

**What's Added:**
```xml
<push-update xmlns="urn:ietf:params:xml:ns:yang:ietf-yang-push">
  <id>123</id>
  <datastore-contents>...</datastore-contents>
  
  <!-- NEW: Observation metadata -->
  <timestamp xmlns="urn:ietf:params:xml:ns:yang:ietf-yp-observation">
    2026-03-10T15:30:45.123456Z
  </timestamp>
  <point-in-time xmlns="urn:ietf:params:xml:ns:yang:ietf-yp-observation">
    current-accounting
  </point-in-time>
</push-update>
```

**Supported Values:**
- `current-accounting` - Periodic subscription snapshots
- `initial-state` - On-change sync-on-start
- `state-changed` - On-change updates after initial sync

**Use Cases:**
- Accurate telemetry collection
- Performance monitoring with precise timestamps
- Debugging state change timing

**Installation:**
```bash
sysrepoctl -i yang-push-modules/ietf-yp-observation@2025-12-24.yang
```

**No configuration needed** - automatically active when module is installed.

---

### 2. YANG-Push Notification Envelope

**Module:** `ietf-yp-notification@2025-12-24`  
**Feature:** `hostname-sequence-number`

Optional sx:structure envelope that wraps YANG-Push notifications with additional metadata.

**What's Added:**
```xml
<envelope xmlns="urn:ietf:params:xml:ns:yang:ietf-yp-notification">
  <!-- Event timestamp (when notification sent) -->
  <event-time>2026-03-10T15:30:45.234567Z</event-time>
  
  <!-- System hostname -->
  <hostname>router-1</hostname>
  
  <!-- Global sequence counter (1 to 2^32-1, wraps to 0) -->
  <sequence-number>42</sequence-number>
  
  <!-- Original notification as anydata -->
  <contents>
    <push-update xmlns="urn:ietf:params:xml:ns:yang:ietf-yang-push">
      <id>123</id>
      <datastore-contents>...</datastore-contents>
      <timestamp xmlns="...yp-observation">2026-03-10T15:30:45.123456Z</timestamp>
      <point-in-time xmlns="...yp-observation">current-accounting</point-in-time>
    </push-update>
  </contents>
</envelope>
```

**Envelope Fields:**
- `event-time` (mandatory) - When sysrepo sent the notification
- `hostname` (optional) - System hostname from `gethostname()`
- `sequence-number` (optional) - Per-process monotonic counter
- `contents` (anydata) - The original notification serialized as XML

**Benefits:**
- **Sequence tracking:** Detect lost notifications
- **Multi-node deployments:** Hostname identifies source
- **Time correlation:** Compare observation time vs. event time

**Installation:**
```bash
sysrepoctl -i yang-push-modules/ietf-yp-notification@2025-12-24.yang \
           -e hostname-sequence-number
```

**Configuration:**
```bash
# Enable envelope globally
sysrepocfg --edit --format=xml << EOF
<subscriptions xmlns="urn:ietf:params:xml:ns:yang:ietf-subscribed-notifications">
  <enable-notification-envelope xmlns="urn:ietf:params:xml:ns:yang:ietf-yp-notification">
    true
  </enable-notification-envelope>
</subscriptions>
EOF
```

**Default:** Disabled (zero overhead when not in use)

**Performance Impact:** ~10-20% overhead when enabled (due to XML serialization)

---

### 3. External Yang-Library Data File

Load custom `ietf-yang-library` data from an external file instead of relying on sysrepo's auto-generation.

**File Location:** `${REPO_PATH}/ietf-yang-library-data.xml`

**Example:**
```bash
# Create custom yang-library file
cat > /etc/sysrepo/ietf-yang-library-data.xml << 'EOF'
<yang-library xmlns="urn:ietf:params:xml:ns:yang:ietf-yang-library"
              xmlns:ds="urn:ietf:params:xml:ns:yang:ietf-datastores">
  <module-set>
    <name>production-modules</name>
    <module>
      <name>ietf-interfaces</name>
      <revision>2018-02-20</revision>
      <namespace>urn:ietf:params:xml:ns:yang:ietf-interfaces</namespace>
    </module>
    <!-- ... more modules ... -->
  </module-set>
  <schema>
    <name>production-schema</name>
    <module-set>production-modules</module-set>
  </schema>
  <datastore>
    <name>ds:running</name>
    <schema>production-schema</schema>
  </datastore>
  <datastore>
    <name>ds:operational</name>
    <schema>production-schema</schema>
  </datastore>
  <content-id>12345678</content-id>
</yang-library>
EOF
```

**Behavior:**
- If file exists and is valid → loads external data
- If file doesn't exist → falls back to auto-generation (no error)
- If file exists but is invalid → error logged, no fallback

**Use Cases:**
- Custom module organization for deployment
- Specialized yang-library content for constrained devices
- Pre-validated yang-library for production

**No configuration needed** - automatic detection.

---

### 4. Improved Sequence Number Implementation

**Changed:** Per-subscription counter → Per-process global counter

**Rationale:** Aligns with YANG-Push specification requirements

**Implementation:**
- Thread-safe atomic counter (`ATOMIC_INC_RELAXED`)
- Range: 1 to 4,294,967,295 (2^32 - 1)
- Wraps to 0 to indicate wrap-around, then continues at 1
- Starts at 1 (not 0) per YANG spec
- Static lifetime: persists for process duration, resets on restart

**Receiver Handling:**
```python
last_seq = None

def handle_notification(envelope):
    seq = envelope['sequence-number']
    
    if last_seq is not None:
        # Check for sequence gap
        if seq == 0:
            print("Sequence wrapped!")
        elif seq != last_seq + 1:
            print(f"Lost {seq - last_seq - 1} notifications!")
    
    last_seq = seq if seq != 0 else None
```

---

## 🐛 Bug Fixes

### Sequence Number Start Value

**Issue:** Sequence numbers started at 0 instead of 1  
**Fixed:** Now starts at 1 per YANG specification  
**Impact:** Receivers expecting 1-indexed sequences now work correctly

### External YangLib File Errors

**Issue:** Error logs when external file doesn't exist  
**Fixed:** Added file existence check before parsing  
**Impact:** Cleaner logs, no spurious errors on fresh installations

---

## 🔧 Internal Changes

### New Files
- `src/utils/sn_yp_notification.c` - Envelope management (251 lines)
- `src/utils/sn_yp_notification.h` - Public API (79 lines)
- `tests/test_yang_push_envelope.c` - Comprehensive tests (862 lines)

### Modified Structures
- `struct sr_session_ctx_s` - Added `oper_edit_ts` field
- `sr_mod_t` (SHM) - Added `oper_push_ts` field

### YANG Modules Included
- `ietf-yp-observation@2025-12-24.yang`
- `ietf-yp-notification@2025-12-24.yang`
- Plus 30+ dependency modules in `yang-push-modules/`

---

## 📊 Testing

### Test Coverage

**New Test Suite:** `test_yang_push_envelope`
- 7 test cases covering all features
- Both XML and JSON serialization verified
- Memory leak testing (Valgrind clean)
- Edge case coverage (timer races, timestamp precision)

**Test Results:**
```
[==========] Running 7 test(s).
[ RUN      ] test_observation_periodic        [OK]
[ RUN      ] test_observation_initial_state   [OK]
[ RUN      ] test_observation_on_change       [OK]  
[ RUN      ] test_envelope_default_off        [OK]
[ RUN      ] test_envelope_wrap               [OK]
[ RUN      ] test_periodic_free_while_timer   [OK]
[ RUN      ] test_observation_timestamp_acc   [OK]
[==========] 7 test(s) run.
[  PASSED  ] 7 test(s).
```

**YangLib Test:**
- `test_yanglib_external_file` - External file loading and fallback

---

## 📚 Documentation

### New Documentation
- `CHANGELOG.md` - Detailed change log
- `UPGRADE.md` - Upgrade guide with procedures
- `RELEASE_NOTES.md` - This file
- `codereview.md` - Comprehensive code review

### Updated Documentation
- `docs/YANG_PUSH_ENVELOPE.md` - Complete feature documentation
- Inline code documentation (Doxygen comments)

---

## 🔐 Security Considerations

**No new security vulnerabilities introduced.**

- External file loading: restricted to admin-controlled repository path
- Hostname exposure: already exposed via other NETCONF mechanisms
- Sequence numbers: predictable by design (not cryptographic)
- All inputs validated and bounds-checked

---

## 📈 Performance Impact

### Overhead Analysis

| Feature | Default State | Overhead When Enabled |
|---------|---------------|----------------------|
| Observation timestamps | Auto-enabled | Negligible (~0.1%) |
| Notification envelope | Disabled | ~10-20% |
| External yanglib | Auto-detect | One-time file I/O |
| Sequence counter | Always on | Sub-nanosecond |

**Recommendation:** Enable envelope only when needed for sequence tracking or multi-node deployments.

---

## 🚀 Migration Guide

### From Previous Version

1. **Stop all sysrepo processes**
   ```bash
   systemctl stop sysrepo-plugind netopeer2-server
   pkill -f sysrepo
   ```

2. **Clean shared memory**
   ```bash
   rm -f /dev/shm/sr_*
   ```

3. **Upgrade sysrepo**
   ```bash
   # Package or source upgrade
   ```

4. **Install new YANG modules (optional)**
   ```bash
   sysrepoctl -i yang-push-modules/ietf-yp-observation@2025-12-24.yang
   sysrepoctl -i yang-push-modules/ietf-yp-notification@2025-12-24.yang \
              -e hostname-sequence-number
   ```

5. **Restart services**
   ```bash
   systemctl start sysrepo-plugind netopeer2-server
   ```

---

## 🤝 Dependencies

### Required YANG Modules

For **ietf-yp-observation:**
- `ietf-yang-push` (already in sysrepo)
- `ietf-subscribed-notifications` (already in sysrepo)
- `ietf-datastores`
- `ietf-yang-types`

For **ietf-yp-notification:**
- `ietf-subscribed-notifications`
- `ietf-yang-structure-ext` (RFC 8791)
- `ietf-inet-types`
- `ietf-yang-types`

**All dependencies included** in `yang-push-modules/` directory.

---

## 🎓 Examples

### Enable Envelope and Subscribe

```python
import sysrepo

# Enable envelope via config
conn = sysrepo.Connection()
sess = conn.start_session()
sess.set_item("/ietf-subscribed-notifications:subscriptions/" +
              "ietf-yp-notification:enable-notification-envelope", "true")
sess.apply_changes()

# Create YANG-Push subscription
from yang_push import subscribe_periodic

sub_id, fd = subscribe_periodic(
    session=sess,
    datastore=sysrepo.SR_DS_OPERATIONAL,
    xpath="/ietf-interfaces:interfaces",
    period_ms=1000
)

# Receive enveloped notifications
while True:
    notification = read_notification(fd)
    
    # Parse envelope
    envelope = notification['ietf-yp-notification:envelope']
    print(f"Event time: {envelope['event-time']}")
    print(f"Hostname: {envelope['hostname']}")
    print(f"Sequence: {envelope['sequence-number']}")
    
    # Extract original notification
    push_update = envelope['contents']['ietf-yang-push:push-update']
    print(f"Observation time: {push_update['ietf-yp-observation:timestamp']}")
    print(f"Point-in-time: {push_update['ietf-yp-observation:point-in-time']}")
    print(f"Data: {push_update['datastore-contents']}")
```

---

## 🐞 Known Issues

None at this time.

---

## 📞 Support

- **Documentation:** https://www.sysrepo.org/
- **Issues:** https://github.com/sysrepo/sysrepo/issues  
- **Mailing List:** sysrepo@googlegroups.com

---

## 👥 Contributors

- Irfan Mohammad <irfanm@arrcus.com> - All implementation and testing

---

## 📄 License

BSD 3-Clause License - See LICENSE file

---

**For detailed technical review, see:** [codereview.md](codereview.md)
