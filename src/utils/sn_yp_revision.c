/**
 * @file sn_yp_revision.c
 * @author Irfan Mohammad <irfanm@arrcus.com>
 * @brief ietf-yang-push-revision support
 *
 * Implements:
 *  - validation of module-version-subs constraints from establish/modify-subscription
 *  - generation of subscription-started and subscription-modified notifications
 *    augmented with the module-version list and yang-library-content-id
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

#define _GNU_SOURCE

#include "sn_yp_revision.h"

#include <inttypes.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#include <libyang/libyang.h>

#include "common.h"
#include "compat.h"
#include "log.h"
#include "ly_wrap.h"
#include "sn_common.h"
#include "sysrepo.h"

/* -------------------------------------------------------------------------
 * Internal helpers
 * ---------------------------------------------------------------------- */

/**
 * @brief Return the semantic-version extension value for @p mod, if any.
 *
 * The ietf-yang-semver module defines a "version" extension that is placed on
 * revision statements.  libyang stores compiled extensions on the revision
 * array.  We walk the compiled extension instances on each revision looking
 * for one whose definition belongs to "ietf-yang-semver".
 *
 * @param[in]  mod      Module to inspect.
 * @param[out] version  Set to the version string if found, NULL otherwise.
 *                      Points into libyang memory – do not free.
 */
static void
srsn_ypr_get_semver(const struct lys_module *mod, const char **version)
{
    const struct lysc_ext_instance *exts;
    LY_ARRAY_COUNT_TYPE i, j;

    *version = NULL;

    if (!mod->compiled || !mod->compiled->exts) {
        return;
    }

    /* Walk top-level compiled extension instances.  The ietf-yang-semver
     * "version" extension is placed on the revision statement, but libyang
     * hoists them to the module level in the compiled tree. */
    exts = mod->compiled->exts;
    LY_ARRAY_FOR(exts, i) {
        if (exts[i].def && exts[i].def->module &&
                !strcmp(exts[i].def->module->name, "ietf-yang-semver") &&
                !strcmp(exts[i].def->name, "version")) {
            *version = exts[i].argument;
            return;
        }
    }

    /* Also check parsed revisions for the extension argument. */
    if (!mod->parsed) {
        return;
    }
    LY_ARRAY_FOR(mod->parsed->revs, i) {
        LY_ARRAY_FOR(mod->parsed->revs[i].exts, j) {
            if (mod->parsed->revs[i].exts[j].name &&
                    !strncmp(mod->parsed->revs[i].exts[j].name, "ysv:version", 11)) {
                *version = mod->parsed->revs[i].exts[j].argument;
                return;
            }
        }
    }
}

/**
 * @brief Find the child node of @p parent with the given local name, or NULL.
 */
static const struct lyd_node *
srsn_ypr_find_child(const struct lyd_node *parent, const char *name)
{
    const struct lyd_node *child;

    LY_LIST_FOR(lyd_child(parent), child) {
        if (!strcmp(LYD_NAME(child), name)) {
            return child;
        }
    }
    return NULL;
}

/* -------------------------------------------------------------------------
 * Public API
 * ---------------------------------------------------------------------- */

sr_error_info_t *
srsn_ypr_validate_mod_ver_subs(const struct ly_ctx *ly_ctx,
        const struct lyd_node *mod_ver_subs, const char **error_identity)
{
    sr_error_info_t *err_info = NULL;
    const struct lyd_node *entry, *name_node, *rev_node, *ver_node;
    const struct lys_module *ly_mod;
    const char *req_name, *req_rev, *req_ver, *actual_semver;

    if (!mod_ver_subs) {
        /* no constraints requested – always valid */
        return NULL;
    }

    LY_LIST_FOR(mod_ver_subs, entry) {
        /* Only process module-version-subs list entries. */
        if (strcmp(LYD_NAME(entry), "module-version-subs")) {
            continue;
        }

        name_node = srsn_ypr_find_child(entry, "name");
        rev_node  = srsn_ypr_find_child(entry, "revision");
        ver_node  = srsn_ypr_find_child(entry, "version");

        if (!name_node) {
            /* no name – skip */
            continue;
        }

        req_name = lyd_get_value(name_node);
        req_rev  = rev_node ? lyd_get_value(rev_node)  : NULL;
        req_ver  = ver_node ? lyd_get_value(ver_node)  : NULL;

        /* Both revision and version specified – check for incompatibility
         * before we even look up the module. */
        if (req_rev && req_ver) {
            ly_mod = ly_ctx_get_module_implemented(ly_ctx, req_name);
            if (!ly_mod) {
                *error_identity = "ietf-yang-push-revision:incompatible-revision-and-version";
                sr_errinfo_new(&err_info, SR_ERR_UNSUPPORTED,
                        "Module \"%s\": both revision and version specified but module is not implemented.",
                        req_name);
                return err_info;
            }
            srsn_ypr_get_semver(ly_mod, &actual_semver);
            /* If revision matches but version does not (or vice-versa) it is
             * an incompatible combination. */
            int rev_ok = ly_mod->revision && !strcmp(ly_mod->revision, req_rev);
            int ver_ok = actual_semver && !strcmp(actual_semver, req_ver);
            if (!rev_ok || !ver_ok) {
                *error_identity = "ietf-yang-push-revision:incompatible-revision-and-version";
                sr_errinfo_new(&err_info, SR_ERR_UNSUPPORTED,
                        "Module \"%s\": requested revision \"%s\" / version \"%s\" is incompatible "
                        "with the implemented revision \"%s\" / version \"%s\".",
                        req_name, req_rev, req_ver,
                        ly_mod->revision ? ly_mod->revision : "(none)",
                        actual_semver ? actual_semver : "(none)");
                return err_info;
            }
            continue;
        }

        if (req_rev) {
            ly_mod = ly_ctx_get_module_implemented(ly_ctx, req_name);
            if (!ly_mod || !ly_mod->revision || strcmp(ly_mod->revision, req_rev)) {
                *error_identity = "ietf-yang-push-revision:revision-unsupported";
                sr_errinfo_new(&err_info, SR_ERR_UNSUPPORTED,
                        "Module \"%s\" revision \"%s\" is not supported (implemented: \"%s\").",
                        req_name, req_rev,
                        (ly_mod && ly_mod->revision) ? ly_mod->revision : "(not implemented)");
                return err_info;
            }
            continue;
        }

        if (req_ver) {
            ly_mod = ly_ctx_get_module_implemented(ly_ctx, req_name);
            srsn_ypr_get_semver(ly_mod ? ly_mod : NULL, &actual_semver);
            if (!ly_mod || !actual_semver || strcmp(actual_semver, req_ver)) {
                *error_identity = "ietf-yang-push-revision:version-unsupported";
                sr_errinfo_new(&err_info, SR_ERR_UNSUPPORTED,
                        "Module \"%s\" version \"%s\" is not supported (implemented: \"%s\").",
                        req_name, req_ver,
                        actual_semver ? actual_semver : "(none)");
                return err_info;
            }
            continue;
        }

        /* Only name given – verify the module is implemented. */
        if (!ly_ctx_get_module_implemented(ly_ctx, req_name)) {
            *error_identity = "ietf-yang-push-revision:revision-unsupported";
            sr_errinfo_new(&err_info, SR_ERR_UNSUPPORTED,
                    "Module \"%s\" is not implemented.", req_name);
            return err_info;
        }
    }

    return NULL;
}

/**
 * @brief Populate the ietf-yang-push-revision augments on a notification tree.
 *
 * Adds a module-version entry for every implemented module in the context and
 * sets yang-library-content-id.  No-op if the ietf-yang-push-revision module
 * is not installed.
 *
 * @param[in]     conn    Connection (used to obtain content-id).
 * @param[in]     ly_ctx  Libyang context (caller holds the context lock).
 * @param[in,out] ly_ntf  Notification tree to augment.
 * @param[in]     ntf_path  YANG path prefix for the notification node,
 *                          e.g. "/ietf-subscribed-notifications:subscription-started".
 * @return err_info, NULL on success.
 */
static sr_error_info_t *
srsn_ypr_add_module_versions(sr_conn_ctx_t *conn, const struct ly_ctx *ly_ctx,
        struct lyd_node *ly_ntf, const char *ntf_path)
{
    sr_error_info_t *err_info = NULL;
    const struct lys_module *ly_mod;
    const char *semver;
    uint32_t idx, content_id;
    char name_path[1024], rev_path[1024], ver_path[1024], content_id_str[32];

    if (!ly_ctx_get_module_implemented(ly_ctx, "ietf-yang-push-revision")) {
        /* module not installed – nothing to do */
        return NULL;
    }

    /* Enumerate all implemented modules and add a module-version entry for each. */
    idx = 0;
    while ((ly_mod = ly_ctx_get_module_iter(ly_ctx, &idx))) {
        if (!ly_mod->implemented || !ly_mod->revision) {
            continue;
        }
        /* Skip internal / meta modules that are not meaningful to report. */
        if (!strcmp(ly_mod->name, "ietf-yang-push-revision") ||
                !strcmp(ly_mod->name, "ietf-yang-revisions") ||
                !strcmp(ly_mod->name, "ietf-yang-semver")) {
            continue;
        }

        /* Build the leaf paths for this list entry directly. */
        snprintf(name_path, sizeof name_path,
                "%s/ietf-yang-push-revision:module-version[name='%s']/name",
                ntf_path, ly_mod->name);
        snprintf(rev_path, sizeof rev_path,
                "%s/ietf-yang-push-revision:module-version[name='%s']/revision",
                ntf_path, ly_mod->name);
        snprintf(ver_path, sizeof ver_path,
                "%s/ietf-yang-push-revision:module-version[name='%s']/version",
                ntf_path, ly_mod->name);

        if ((err_info = sr_lyd_new_path(ly_ntf, NULL, name_path, ly_mod->name, 0, NULL, NULL))) {
            goto cleanup;
        }
        if ((err_info = sr_lyd_new_path(ly_ntf, NULL, rev_path, ly_mod->revision, 0, NULL, NULL))) {
            goto cleanup;
        }

        srsn_ypr_get_semver(ly_mod, &semver);
        if (semver) {
            if ((err_info = sr_lyd_new_path(ly_ntf, NULL, ver_path, semver, 0, NULL, NULL))) {
                goto cleanup;
            }
        }
    }

    /* Add yang-library-content-id. */
    content_id = sr_get_content_id(conn);
    snprintf(content_id_str, sizeof content_id_str, "0x%08" PRIx32, content_id);

    snprintf(name_path, sizeof name_path,
            "%s/ietf-yang-push-revision:yang-library-content-id", ntf_path);
    if ((err_info = sr_lyd_new_path(ly_ntf, NULL, name_path, content_id_str, 0, NULL, NULL))) {
        goto cleanup;
    }

cleanup:
    return err_info;
}

sr_error_info_t *
srsn_ntf_send_started(struct srsn_sub *sub)
{
    sr_error_info_t *err_info = NULL;
    struct lyd_node *ly_ntf = NULL;
    const struct ly_ctx *ly_ctx;
    char buf[26];
    struct timespec ts;

    ly_ctx = sr_acquire_context(sub->conn);

    sprintf(buf, "%" PRIu32, sub->id);
    if ((err_info = sr_lyd_new_path(NULL, ly_ctx,
            "/ietf-subscribed-notifications:subscription-started/id", buf, 0,
            &ly_ntf, NULL))) {
        goto cleanup;
    }

    if ((err_info = srsn_ypr_add_module_versions(sub->conn, ly_ctx, ly_ntf,
            "/ietf-subscribed-notifications:subscription-started"))) {
        goto cleanup;
    }

    sr_realtime_get(&ts);
    if ((err_info = srsn_ntf_send(sub, &ts, ly_ntf))) {
        goto cleanup;
    }

cleanup:
    lyd_free_tree(ly_ntf);
    sr_release_context(sub->conn);
    return err_info;
}

sr_error_info_t *
srsn_ntf_send_modified(struct srsn_sub *sub)
{
    sr_error_info_t *err_info = NULL;
    struct lyd_node *ly_ntf = NULL;
    const struct ly_ctx *ly_ctx;
    char buf[26];
    struct timespec ts;

    ly_ctx = sr_acquire_context(sub->conn);

    sprintf(buf, "%" PRIu32, sub->id);
    if ((err_info = sr_lyd_new_path(NULL, ly_ctx,
            "/ietf-subscribed-notifications:subscription-modified/id", buf, 0,
            &ly_ntf, NULL))) {
        goto cleanup;
    }

    if ((err_info = srsn_ypr_add_module_versions(sub->conn, ly_ctx, ly_ntf,
            "/ietf-subscribed-notifications:subscription-modified"))) {
        goto cleanup;
    }

    sr_realtime_get(&ts);
    if ((err_info = srsn_ntf_send(sub, &ts, ly_ntf))) {
        goto cleanup;
    }

cleanup:
    lyd_free_tree(ly_ntf);
    sr_release_context(sub->conn);
    return err_info;
}
