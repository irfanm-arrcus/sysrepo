# Changelog

All notable changes to this project will be documented in this file.

## [Unreleased]

### ⚠️ Breaking Changes

- **SHM Version Bump: 23 → 25**
  - **Impact:** Requires full sysrepo restart when upgrading
  - **Reason:** Added `oper_push_ts` field to `sr_mod_t` structure and `oper_edit_ts` to session context
  - **Migration:** See [UPGRADE.md](UPGRADE.md) for upgrade procedure
  - **Cannot mix:** Old and new binaries cannot coexist (incompatible SHM format)

### Added

#### YANG-Push Enhancements

- **Observation Timestamps** (`ietf-yp-observation`)
  - Accurate timestamp tracking for operational data changes
  - `timestamp` leaf on push-update/push-change-update notifications
  - `point-in-time` enumeration: current-accounting, initial-state, state-changed
  - Session-level `oper_edit_ts` tracking for precise observation time
  - Module-level `oper_push_ts` in shared memory for operational data

- **Notification Envelope** (`ietf-yp-notification`)
  - Optional sx:structure envelope wrapping YANG-Push notifications
  - `event-time` - when notification was generated
  - `hostname` - system hostname (feature: hostname-sequence-number)
  - `sequence-number` - per-process global counter (1 to 2^32-1, wraps to 0)
  - `contents` - anydata containing serialized notification as XML
  - Configuration via `/ietf-subscribed-notifications:subscriptions/enable-notification-envelope`
  - Runtime enable/disable support with atomic flag
  - Zero overhead when disabled (off by default)

- **SR_OPER Flags for YANG-Push**
  - Added `SR_OPER_NO_PUSH_NP_CONT | SR_OPER_NO_SUBS` flags for operational datastore subscriptions
  - Prevents recursive notification loops when reading operational data

#### YangLib External File Support

- Load ietf-yang-library data from external file: `${REPO_PATH}/ietf-yang-library-data.xml`
- Graceful fallback to internal generation if file doesn't exist
- Enables custom yang-library content for specialized deployments
- File existence check prevents parse errors

### Fixed

- YANG-Push sequence numbers now start at 1 (per YANG spec) instead of 0
- File existence check before parsing external yanglib file (prevents error logs)

### Changed

- Sequence number changed from per-subscription to per-process global counter
  - Aligns with YANG-Push specification requirements
  - Uses thread-safe atomic operations (ATOMIC_INC_RELAXED)
  - Counter is static and persists for process lifetime

### Documentation

- Added comprehensive documentation in `docs/YANG_PUSH_ENVELOPE.md`
- Added code review document (`codereview.md`)
- Added upgrade guide (`UPGRADE.md`)
- New unit tests: `test_yang_push_envelope.c` (7 test cases, 862 lines)
- Test coverage for yanglib external file loading

### Internal Changes

- New files: `src/utils/sn_yp_notification.c` and `.h` for envelope management
- Extended session context with `oper_edit_ts` field
- Extended module SHM with `oper_push_ts` field
- Refactored timestamp tracking in YANG-Push notification building

