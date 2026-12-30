#pragma once

#include "castlemist/core/content_pack.h"
#include "castlemist/db/index_db.h"

#include <windows.h>
#include <algorithm>
#include <array>
#include <string>
#include <vector>

namespace castlemist::ui {

struct ExplorerChoice {
    std::wstring label;
    uint32_t file = 0, id = 0;
    bool prop = false;
    bool apiSkin = false;
    uint32_t defaultSkin = 0;

    bool matches(const std::wstring& query) const {
        if (query.starts_with(L"#")) return id && query==L"#"+std::to_wstring(id);
        return query.empty() || FindNLSStringEx(LOCALE_NAME_USER_DEFAULT, FIND_FROMSTART | NORM_IGNORECASE,
            label.c_str(), -1, query.c_str(), -1, nullptr, nullptr, nullptr, 0) >= 0;
    }

    int priority(const std::wstring& query, uint32_t exact) const {
        if (exact && file==exact) return 4;
        if (!query.empty() && exact && id==exact) return 3;
        const size_t n = label.find(L"  ");
        if (query.size()!=std::min(n,label.size()) ||
            CompareStringOrdinal(label.c_str(),int(query.size()),query.c_str(),-1,TRUE)!=CSTR_EQUAL)
            return 0;
        // A public mount and several internal variants can share a name.
        return apiSkin ? 2 : 1;
    }
};

using ExplorerLists = std::array<std::vector<ExplorerChoice>,3>;

inline ExplorerLists explorerLists(const core::ExplorerCatalog& catalog, const db::ApiCatalog& api,
                                   const std::unordered_map<uint32_t,std::wstring>& localized) {
    ExplorerLists lists;
    auto name = [&](uint32_t type, uint32_t id, uint32_t text) -> std::wstring {
        auto it = api.names.find(db::ApiCatalog::key(type,id));
        if (it != api.names.end()) return it->second;
        if (auto label = localized.find(text); text && label != localized.end()) return label->second;
        return {};
    };
    std::unordered_map<uint32_t,std::wstring> mounts;
    for (const auto& e : catalog.items)
        if (e.type==302) mounts.emplace(e.id,name(e.type,e.id,e.name_text_id));
    constexpr const wchar_t* slots[] = {L"Chair",L"Instrument",L"Held item",L"Toy",L"Tonic"};
    for (const auto& e : catalog.items) {
        const int list = e.type==302 ? 0 : e.type==48 ? 1 : 2;
        auto title = name(e.type,e.id,e.name_text_id);
        std::wstring family;
        if (e.type==302) {
            if (auto it=mounts.find(e.family); it!=mounts.end()) family = it->second;
        } else if (e.type==410 && e.family<std::size(slots)) family = slots[e.family];
        if (title.empty()) title = list==0 ? L"Mount skin" : list==1 ? L"Mini" : L"Novelty";
        if (!family.empty() && title!=family) title += L"  ["+family+L"]";
        title += L"  #"+std::to_wstring(e.id);
        auto add = [&](uint32_t file) {
            auto label = title + (file ? L"  /  "+std::to_wstring(file) : L"  /  No model");
            const bool apiSkin = e.type==302 && api.icons.contains(db::ApiCatalog::key(e.type,e.id));
            lists[list].push_back({std::move(label),file,e.id,e.type==410 && e.family!=0,apiSkin,
                                   e.type==302 ? e.family : 0});
        };
        if (e.models.empty()) add(0);
        for (auto file : e.models) add(file);
    }
    // The original examples remain usable on partial archives and without
    // an API import. Keep distinct collectibles sharing the same model.
    auto sample = [&](int list, const wchar_t* label, uint32_t file) {
        auto& rows = lists[list];
        auto found = std::find_if(rows.begin(),rows.end(),[&](auto& row){ return row.file==file; });
        if (found==rows.end()) rows.push_back({std::wstring(label)+L"  /  "+std::to_wstring(file),file});
        else if (!found->matches(label)) found->label = std::wstring(label)+L"  /  "+found->label;
    };
    sample(0,L"Raptor",1749836);
    sample(0,L"Springer",1750673);
    sample(0,L"Spooky Springer",1862505);
    sample(1,L"Rabbit",26096);
    sample(1,L"Cat",2418392);
    sample(2,L"Stool",70005);
    sample(2,L"Bench",57789);
    for (auto& rows : lists)
        std::sort(rows.begin(),rows.end(),[](const auto& a,const auto& b){
            return CompareStringOrdinal(a.label.c_str(),-1,b.label.c_str(),-1,TRUE)==CSTR_LESS_THAN;
        });
    return lists;
}

} // namespace castlemist::ui
