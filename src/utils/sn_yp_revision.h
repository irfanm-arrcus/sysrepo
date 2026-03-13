/**
 * @file sn_yp_revision.h
 * @author Irfan Mohammad <irfanm@arrcus.com>
 * @brief ietf-yang-push-revision support header
 *
 * @copyright
 * Copyright (c) 2026 Arrcus, Inc.
 *
 * This source code is licensed under BSD 3-Clause License (the "License").
 * You may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *     https://opensource.org/licenses/BSD-3-Clause
 */

#ifndef SN_YP_REVISION_H_
#define SN_YP_REVISION_H_

#include "common.h"
#include "sn_common.h"

/**
 * @brief Validate a requested module-version-subs list from an
 *        establish-subscription or modify-subscription RPC input against the
 *        modules actually present in the libyang context.
 *
 * For each entry in @p mod_ver_subs_node (the
 * ietf-yang-push-revision:module-version-subs list), the function checks
 * that the named module is implemented and that the requested revision or
 * semantic version matches exactly.  If both revision and version are absent
 * the entry is accepted without further checks.
 *
 * On the first mismatch an appropriate error identity is returned:
 *   - ypr:revision-unsupported       – revision present and does not match
 *   - ypr:version-unsupported        – version present and does not match
 *   - ypr:incompatible-revision-and-version – both present but inconsistent
 *
 * @param[in]  ly_ctx          Libyang context (must already be locked by caller).
 * @param[in]  mod_ver_subs    First node of the module-version-subs list, or
 *                             NULL when the augment is absent / empty.
 * @param[out] error_identity  Set to a static identity string on mismatch
 *                             (e.g. "ietf-yang-push-revision:revision-unsupported").
 *                             Undefined on success.
 * @return err_info, NULL on success (all constraints satisfied).
 */
sr_error_info_t *srsn_ypr_validate_mod_ver_subs(const struct ly_ctx *ly_ctx,
        const struct lyd_node *mod_ver_subs, const char **error_identity);

/**
 * @brief Send a 'subscription-started' notification for @p sub.
 *
 * Populates the ietf-yang-push-revision augments (module-version list and
 * yang-library-content-id) when the ietf-yang-push-revision module is
 * installed in the context.
 *
 * @param[in] sub Subscription that has just started.
 * @return err_info, NULL on success.
 */
sr_error_info_t *srsn_ntf_send_started(struct srsn_sub *sub);

/**
 * @brief Send a 'subscription-modified' notification for @p sub.
 *
 * Populates the ietf-yang-push-revision augments (module-version list and
 * yang-library-content-id) when the ietf-yang-push-revision module is
 * installed in the context.
 *
 * @param[in] sub Subscription that has just been modified.
 * @return err_info, NULL on success.
 */
sr_error_info_t *srsn_ntf_send_modified(struct srsn_sub *sub);

#endif /* SN_YP_REVISION_H_ */
