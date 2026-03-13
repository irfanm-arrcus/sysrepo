/**
 * @file test_yang_push_revision.c
 * @author Irfan Mohammad <irfanm@arrcus.com>
 * @brief Tests for ietf-yang-push-revision support:
 *        - module-version-subs validation in establish/modify-subscription
 *        - subscription-started notification with module-version augments
 *        - subscription-modified notification with module-version augments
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

#include <errno.h>
#include <inttypes.h>
#include <setjmp.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <cmocka.h>
#include <libyang/libyang.h>

#include "common_types.h"
#include "sysrepo.h"
#include "tcommon.h"
#include "utils/subscribed_notifications.h"

/* Search path covers all required modules */
#define YPR_SEARCH_DIRS \
    TESTS_SRC_DIR "/../modules/subscribed_notifications:" \
    TESTS_SRC_DIR "/../yang-push-modules"

/* Namespaces */
#define NS_SN   "urn:ietf:params:xml:ns:yang:ietf-subscribed-notifications"
#define NS_YPR  "urn:ietf:params:xml:ns:yang:ietf-yang-push-revision"

struct state {
    sr_conn_ctx_t *conn;
    const struct ly_ctx *ly_ctx;
    sr_session_ctx_t *sess;
};

/* ------------------------------------------------------------------ setup */

static int
setup(void **state)
{
    struct state *st;
    const char *schema_paths[] = {
        TESTS_SRC_DIR "/../modules/subscribed_notifications/ietf-subscribed-notifications@2019-09-09.yang",
        TESTS_SRC_DIR "/../modules/subscribed_notifications/ietf-yang-push@2019-09-09.yang",
        TESTS_SRC_DIR "/../yang-push-modules/ietf-system-capabilities@2022-02-17.yang",
        TESTS_SRC_DIR "/../yang-push-modules/ietf-notification-capabilities@2022-02-17.yang",
        TESTS_SRC_DIR "/../yang-push-modules/ietf-yang-revisions.yang",
        TESTS_SRC_DIR "/../yang-push-modules/ietf-yang-semver.yang",
        TESTS_SRC_DIR "/../yang-push-modules/ietf-yang-push-revision@2025-12-07.yang",
        TESTS_SRC_DIR "/../modules/subscribed_notifications/ietf-interfaces@2018-02-20.yang",
        TESTS_SRC_DIR "/../modules/subscribed_notifications/iana-if-type@2014-05-08.yang",
        NULL
    };
    const char *sn_feats[]  = {"replay", NULL};
    const char *yp_feats[]  = {"on-change", NULL};
    const char **features[] = {
        sn_feats,   /* ietf-subscribed-notifications */
        yp_feats,   /* ietf-yang-push */
        NULL,       /* ietf-system-capabilities */
        NULL,       /* ietf-notification-capabilities */
        NULL,       /* ietf-yang-revisions */
        NULL,       /* ietf-yang-semver */
        NULL,       /* ietf-yang-push-revision */
        NULL,       /* ietf-interfaces */
        NULL,       /* iana-if-type */
        NULL
    };

    st = calloc(1, sizeof *st);
    *state = st;

    if (sr_connect(0, &st->conn)) {
        return 1;
    }
    if (sr_install_modules(st->conn, schema_paths, YPR_SEARCH_DIRS, features)) {
        return 1;
    }
    st->ly_ctx = sr_acquire_context(st->conn);
    if (sr_session_start(st->conn, SR_DS_RUNNING, &st->sess)) {
        return 1;
    }
    return 0;
}

static int
teardown(void **state)
{
    struct state *st = (struct state *)*state;
    int ret = 0;

    if (st->ly_ctx) {
        sr_release_context(st->conn);
    }

    if (st->conn) {
        const char *module_names[] = {
            "ietf-yang-push-revision",
            "ietf-yang-semver",
            "ietf-yang-revisions",
            "ietf-notification-capabilities",
            "ietf-system-capabilities",
            "ietf-yang-push",
            "ietf-subscribed-notifications",
            "ietf-network-instance",
            "ietf-ip",
            "iana-if-type",
            "ietf-interfaces",
            NULL
        };
        ret = sr_remove_modules(st->conn, module_names, 0);
        assert_int_equal(SR_ERR_OK, ret);
        sr_disconnect(st->conn);
    }

    free(st);
    return ret;
}

/* ------------------------------------------------------------------ helpers */

/**
 * @brief Build a module-version-subs LYB tree for a single module entry.
 *
 * @param[in]  ly_ctx    Libyang context.
 * @param[in]  mod_name  Module name.
 * @param[in]  revision  Optional revision date string (YYYY-MM-DD), or NULL.
 * @param[in]  version   Optional semantic version string, or NULL.
 * @param[out] node      Created tree root (subscription-started node used as
 *                       anchor; caller must free with lyd_free_all()).
 */
static void
build_mod_ver_subs(const struct ly_ctx *ly_ctx, const char *mod_name,
        const char *revision, const char *version, struct lyd_node **node)
{
    char path[512];

    /* anchor: subscription-started/id is a convenient top-level node */
    assert_int_equal(LY_SUCCESS,
            lyd_new_path(NULL, ly_ctx,
                    "/ietf-subscribed-notifications:subscription-started"
                    "/ietf-yang-push-revision:module-version-subs[name='"
                    "placeholder']/name",
                    "placeholder", 0, node));

    /* overwrite with the real name */
    snprintf(path, sizeof path,
            "/ietf-subscribed-notifications:subscription-started"
            "/ietf-yang-push-revision:module-version-subs[name='%s']/name",
            mod_name);
    lyd_new_path(*node, ly_ctx, path, mod_name, LYD_NEW_PATH_UPDATE, NULL);

    if (revision) {
        snprintf(path, sizeof path,
                "/ietf-subscribed-notifications:subscription-started"
                "/ietf-yang-push-revision:module-version-subs[name='%s']/revision",
                mod_name);
        lyd_new_path(*node, ly_ctx, path, revision, 0, NULL);
    }
    if (version) {
        snprintf(path, sizeof path,
                "/ietf-subscribed-notifications:subscription-started"
                "/ietf-yang-push-revision:module-version-subs[name='%s']/version",
                mod_name);
        lyd_new_path(*node, ly_ctx, path, version, 0, NULL);
    }
}

/**
 * @brief Return the module-version-subs list node from a parsed tree.
 *
 * Walks @p root looking for the first ietf-yang-push-revision:module-version-subs
 * child and returns it.
 */
static const struct lyd_node *
find_mod_ver_subs(const struct lyd_node *root)
{
    const struct lyd_node *n;

    LY_LIST_FOR(lyd_child(root), n) {
        if (!strcmp(LYD_NAME(n), "module-version-subs")) {
            return n;
        }
    }
    return NULL;
}

/* ------------------------------------------------------------------ tests */

/**
 * TEST: validate_no_constraints
 *
 * Passing NULL for mod_ver_subs must always succeed: the subscription is
 * established without error.
 */
static void
test_validate_no_constraints(void **state)
{
    struct state *st = *state;
    int fd;
    uint32_t sub_id;

    assert_int_equal(SR_ERR_OK,
            srsn_yang_push_periodic(st->sess, SR_DS_RUNNING, NULL, 5000,
                    NULL, NULL, NULL, &fd, &sub_id));

    srsn_terminate(sub_id, NULL);
    close(fd);
}

/**
 * TEST: validate_correct_revision
 *
 * Requesting the exact revision that is installed must succeed.
 * ietf-yang-push is installed at revision 2019-09-09.
 */
static void
test_validate_correct_revision(void **state)
{
    struct state *st = *state;
    struct lyd_node *tree = NULL;
    int fd = -1;
    uint32_t sub_id = 0;

    build_mod_ver_subs(st->ly_ctx, "ietf-yang-push", "2019-09-09", NULL, &tree);
    const struct lyd_node *mvs = find_mod_ver_subs(tree);
    assert_non_null(mvs);

    assert_int_equal(SR_ERR_OK,
            srsn_yang_push_periodic(st->sess, SR_DS_RUNNING, NULL, 5000,
                    NULL, NULL, mvs, &fd, &sub_id));

    srsn_terminate(sub_id, NULL);
    close(fd);
    lyd_free_all(tree);
}

/**
 * TEST: validate_wrong_revision
 *
 * Requesting a revision that is NOT installed must cause the subscription
 * call to fail with a non-OK error code.
 */
static void
test_validate_wrong_revision(void **state)
{
    struct state *st = *state;
    struct lyd_node *tree = NULL;
    int fd = -1;
    uint32_t sub_id = 0;
    int ret;

    build_mod_ver_subs(st->ly_ctx, "ietf-yang-push", "2099-01-01", NULL, &tree);
    const struct lyd_node *mvs = find_mod_ver_subs(tree);
    assert_non_null(mvs);

    ret = srsn_yang_push_periodic(st->sess, SR_DS_RUNNING, NULL, 5000,
            NULL, NULL, mvs, &fd, &sub_id);
    assert_int_not_equal(ret, SR_ERR_OK);
    assert_int_equal(fd, -1);
    assert_int_equal(sub_id, 0);

    lyd_free_all(tree);
}

/**
 * TEST: validate_unknown_module
 *
 * Requesting a module that is not implemented at all must also fail.
 */
static void
test_validate_unknown_module(void **state)
{
    struct state *st = *state;
    struct lyd_node *tree = NULL;
    int fd = -1;
    uint32_t sub_id = 0;
    int ret;

    build_mod_ver_subs(st->ly_ctx, "ietf-nonexistent-module", "2019-09-09", NULL, &tree);
    const struct lyd_node *mvs = find_mod_ver_subs(tree);
    assert_non_null(mvs);

    ret = srsn_yang_push_periodic(st->sess, SR_DS_RUNNING, NULL, 5000,
            NULL, NULL, mvs, &fd, &sub_id);
    assert_int_not_equal(ret, SR_ERR_OK);
    assert_int_equal(fd, -1);
    assert_int_equal(sub_id, 0);

    lyd_free_all(tree);
}

/**
 * TEST: periodic_subscription_started
 *
 * A successful periodic subscription must immediately produce a
 * subscription-started notification on the pipe.
 * When ietf-yang-push-revision is installed the notification must include
 * the module-version list and yang-library-content-id augments.
 */
static void
test_periodic_subscription_started(void **state)
{
    struct state *st = *state;
    struct lyd_node *notif = NULL;
    struct lyd_node *mv_node = NULL;
    int fd;
    uint32_t sub_id;
    struct timespec ts;

    assert_int_equal(SR_ERR_OK,
            srsn_yang_push_periodic(st->sess, SR_DS_RUNNING, NULL, 5000,
                    NULL, NULL, NULL, &fd, &sub_id));

    /* The first notification on the pipe must be subscription-started. */
    assert_int_equal(SR_ERR_OK, srsn_poll(fd, 2000));
    assert_int_equal(SR_ERR_OK, srsn_read_notif(fd, st->ly_ctx, &ts, &notif));
    assert_non_null(notif);

    /* Check it is subscription-started. */
    assert_string_equal(LYD_NAME(notif), "subscription-started");

    /* Must contain ietf-yang-push-revision:module-version list. */
    assert_int_equal(LY_SUCCESS,
            lyd_find_path(notif, "ietf-yang-push-revision:module-version", 0, &mv_node));
    assert_non_null(mv_node);

    /* Must contain yang-library-content-id. */
    struct lyd_node *cid_node = NULL;
    assert_int_equal(LY_SUCCESS,
            lyd_find_path(notif, "ietf-yang-push-revision:yang-library-content-id", 0, &cid_node));
    assert_non_null(cid_node);
    assert_non_null(lyd_get_value(cid_node));

    lyd_free_tree(notif);
    srsn_terminate(sub_id, NULL);
    close(fd);
}

/**
 * TEST: on_change_subscription_started
 *
 * A successful on-change subscription must immediately produce a
 * subscription-started notification on the pipe (possibly after the
 * sync-on-start push-change-update if enabled, but here sync_on_start=0).
 */
static void
test_on_change_subscription_started(void **state)
{
    struct state *st = *state;
    struct lyd_node *notif = NULL;
    struct lyd_node *mv_node = NULL;
    int fd;
    uint32_t sub_id;
    struct timespec ts;

    assert_int_equal(SR_ERR_OK,
            srsn_yang_push_on_change(st->sess, SR_DS_RUNNING, NULL, 0, 0,
                    NULL, NULL, 0, NULL, NULL, &fd, &sub_id));

    /* First notification must be subscription-started. */
    assert_int_equal(SR_ERR_OK, srsn_poll(fd, 2000));
    assert_int_equal(SR_ERR_OK, srsn_read_notif(fd, st->ly_ctx, &ts, &notif));
    assert_non_null(notif);

    assert_string_equal(LYD_NAME(notif), "subscription-started");

    assert_int_equal(LY_SUCCESS,
            lyd_find_path(notif, "ietf-yang-push-revision:module-version", 0, &mv_node));
    assert_non_null(mv_node);

    lyd_free_tree(notif);
    srsn_terminate(sub_id, NULL);
    close(fd);
}

/**
 * TEST: subscription_modified_on_xpath_change
 *
 * After modifying the xpath filter of a periodic subscription, a
 * subscription-modified notification must arrive on the pipe.
 */
static void
test_subscription_modified_on_xpath_change(void **state)
{
    struct state *st = *state;
    struct lyd_node *notif = NULL;
    int fd;
    uint32_t sub_id;
    struct timespec ts;

    assert_int_equal(SR_ERR_OK,
            srsn_yang_push_periodic(st->sess, SR_DS_RUNNING, NULL, 5000,
                    NULL, NULL, NULL, &fd, &sub_id));

    /* Drain the subscription-started notification first. */
    assert_int_equal(SR_ERR_OK, srsn_poll(fd, 2000));
    assert_int_equal(SR_ERR_OK, srsn_read_notif(fd, st->ly_ctx, &ts, &notif));
    assert_string_equal(LYD_NAME(notif), "subscription-started");
    lyd_free_tree(notif);
    notif = NULL;

    /* Now modify the xpath filter. */
    assert_int_equal(SR_ERR_OK,
            srsn_modify_xpath_filter(sub_id, "/ietf-interfaces:interfaces"));

    /* A subscription-modified notification must follow. */
    assert_int_equal(SR_ERR_OK, srsn_poll(fd, 2000));
    assert_int_equal(SR_ERR_OK, srsn_read_notif(fd, st->ly_ctx, &ts, &notif));
    assert_non_null(notif);
    assert_string_equal(LYD_NAME(notif), "subscription-modified");

    /* Must carry module-version augments. */
    struct lyd_node *mv_node = NULL;
    assert_int_equal(LY_SUCCESS,
            lyd_find_path(notif, "ietf-yang-push-revision:module-version", 0, &mv_node));
    assert_non_null(mv_node);

    lyd_free_tree(notif);
    srsn_terminate(sub_id, NULL);
    close(fd);
}

/**
 * TEST: subscription_modified_on_period_change
 *
 * After changing the period of a periodic subscription, a
 * subscription-modified notification must arrive.
 */
static void
test_subscription_modified_on_period_change(void **state)
{
    struct state *st = *state;
    struct lyd_node *notif = NULL;
    int fd;
    uint32_t sub_id;
    struct timespec ts;

    assert_int_equal(SR_ERR_OK,
            srsn_yang_push_periodic(st->sess, SR_DS_RUNNING, NULL, 5000,
                    NULL, NULL, NULL, &fd, &sub_id));

    /* Drain subscription-started. */
    assert_int_equal(SR_ERR_OK, srsn_poll(fd, 2000));
    assert_int_equal(SR_ERR_OK, srsn_read_notif(fd, st->ly_ctx, &ts, &notif));
    assert_string_equal(LYD_NAME(notif), "subscription-started");
    lyd_free_tree(notif);
    notif = NULL;

    /* Modify period. */
    assert_int_equal(SR_ERR_OK,
            srsn_yang_push_modify_periodic(sub_id, 10000, NULL));

    /* subscription-modified must follow. */
    assert_int_equal(SR_ERR_OK, srsn_poll(fd, 2000));
    assert_int_equal(SR_ERR_OK, srsn_read_notif(fd, st->ly_ctx, &ts, &notif));
    assert_non_null(notif);
    assert_string_equal(LYD_NAME(notif), "subscription-modified");

    lyd_free_tree(notif);
    srsn_terminate(sub_id, NULL);
    close(fd);
}

/**
 * TEST: validate_reject_rejects_subscription
 *
 * Passing a wrong revision as mod_ver_subs must cause
 * srsn_yang_push_periodic to fail and return a non-zero error code.
 * No subscription should be created.
 */
static void
test_validate_reject_rejects_subscription(void **state)
{
    struct state *st = *state;
    struct lyd_node *tree = NULL;
    int fd = -1;
    uint32_t sub_id = 0;
    int ret;

    build_mod_ver_subs(st->ly_ctx, "ietf-yang-push", "2099-01-01", NULL, &tree);
    const struct lyd_node *mvs = find_mod_ver_subs(tree);
    assert_non_null(mvs);

    ret = srsn_yang_push_periodic(st->sess, SR_DS_RUNNING, NULL, 5000,
            NULL, NULL, mvs, &fd, &sub_id);
    assert_int_not_equal(ret, SR_ERR_OK);
    assert_int_equal(fd, -1);
    assert_int_equal(sub_id, 0);

    lyd_free_all(tree);
}

/**
 * TEST: module_version_entries_have_name_and_revision
 *
 * Each entry in the module-version list in subscription-started must have
 * non-empty name and revision leaves.
 */
static void
test_module_version_entries_have_name_and_revision(void **state)
{
    struct state *st = *state;
    struct lyd_node *notif = NULL;
    int fd;
    uint32_t sub_id;
    struct timespec ts;

    assert_int_equal(SR_ERR_OK,
            srsn_yang_push_periodic(st->sess, SR_DS_RUNNING, NULL, 5000,
                    NULL, NULL, NULL, &fd, &sub_id));

    assert_int_equal(SR_ERR_OK, srsn_poll(fd, 2000));
    assert_int_equal(SR_ERR_OK, srsn_read_notif(fd, st->ly_ctx, &ts, &notif));
    assert_non_null(notif);
    assert_string_equal(LYD_NAME(notif), "subscription-started");

    /* Walk all module-version entries and check name + revision are present. */
    const struct lyd_node *child;
    int found_entry = 0;

    LY_LIST_FOR(lyd_child(notif), child) {
        if (strcmp(LYD_NAME(child), "module-version")) {
            continue;
        }
        found_entry = 1;

        struct lyd_node *name_node = NULL, *rev_node = NULL;
        lyd_find_path(child, "name", 0, &name_node);
        lyd_find_path(child, "revision", 0, &rev_node);

        assert_non_null(name_node);
        assert_non_null(rev_node);
        assert_non_null(lyd_get_value(name_node));
        assert_non_null(lyd_get_value(rev_node));
        assert_true(strlen(lyd_get_value(name_node)) > 0);
        assert_true(strlen(lyd_get_value(rev_node)) > 0);
    }

    /* Must have at least one entry. */
    assert_true(found_entry);

    lyd_free_tree(notif);
    srsn_terminate(sub_id, NULL);
    close(fd);
}

/* ------------------------------------------------------------------ main */

int
main(void)
{
    const struct CMUnitTest tests[] = {
        cmocka_unit_test(test_validate_no_constraints),
        cmocka_unit_test(test_validate_correct_revision),
        cmocka_unit_test(test_validate_wrong_revision),
        cmocka_unit_test(test_validate_unknown_module),
        cmocka_unit_test(test_validate_reject_rejects_subscription),
        cmocka_unit_test(test_periodic_subscription_started),
        cmocka_unit_test(test_on_change_subscription_started),
        cmocka_unit_test(test_subscription_modified_on_xpath_change),
        cmocka_unit_test(test_subscription_modified_on_period_change),
        cmocka_unit_test(test_module_version_entries_have_name_and_revision),
    };

    return cmocka_run_group_tests(tests, setup, teardown);
}
