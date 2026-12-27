#include "test_framework.h"
#include "detail/manifest_lookup.h"

using namespace castlemist::ui;

CM_TEST(manifest_lookup, scopes_distinguish_asset_file_and_archive_base_ids) {
    auto portal = [](ManifestId id) { return id.matches(81639, 2892432, 402651); };
    auto other = [](ManifestId id) { return id.matches(71554, 71554, 81639); };
    CHECK(portal(parse_manifest_id(L"81639")) && other(parse_manifest_id(L"81639")));
    CHECK(portal(parse_manifest_id(L" Asset: 81639 ")));
    CHECK_FALSE(other(parse_manifest_id(L"asset:81639")));
    CHECK(other(parse_manifest_id(L"BASE:81639")));
    CHECK_FALSE(portal(parse_manifest_id(L"base:81639")));
    CHECK(portal(parse_manifest_id(L"file:2892432")));
    CHECK_FALSE(portal(parse_manifest_id(L"file:81639")));
    CHECK(parse_manifest_id(L"asset:4294967295").value == UINT32_MAX);
    CHECK(parse_manifest_id(L"asset:4294967296").field == IdField::Asset);
    for (auto s : {L"0", L"base:0", L"asset:4294967296", L"file:42x", L"-1", L"thing:42", L"asset:"}) {
        auto query = parse_manifest_id(s);
        CHECK_FALSE(query.value);
        CHECK_FALSE(query.matches(42, 1, 0));
    }
}

CM_TEST(manifest_lookup, language_pack_requires_a_complete_peer_and_no_local_ids) {
    LanguageGroups groups{{1, {9, 10, 0, false}}, {2, {137, 50, 50, false}}};
    CHECK_FALSE(language_pack_absent(groups, 1)); // only minimal strings are present
    groups[3] = {9, 12, 11, false};
    CHECK_FALSE(language_pack_absent(groups, 1));
    groups[3].found = 12;
    CHECK(language_pack_absent(groups, 1));
    CHECK_FALSE(language_pack_absent(groups, 3));
    CHECK_FALSE(language_pack_absent(groups, 99));
    groups[1].has_other_version = true;
    CHECK_FALSE(language_pack_absent(groups, 1));
    groups[1] = {9, 10, 1, false};
    CHECK_FALSE(language_pack_absent(groups, 1));
    groups[1] = {9, 0, 0, false};
    CHECK_FALSE(language_pack_absent(groups, 1));
    groups[4] = {1, 3, 0, false};
    groups[5] = {1, 3, 3, false};
    CHECK_FALSE(language_pack_absent(groups, 4));
}
