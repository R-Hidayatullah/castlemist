/// Tools > NPC Browser: species resources and independently resolved text/voice.
#include "detail/app_state.h"
#include "castlemist/core/text.h"
#include "castlemist/db/npc_browser.h"
#include "castlemist/format/strs_keys.h"
#include <algorithm>
#include <cwchar>
#include <set>
#include <stdexcept>
#include <mutex>
#include <thread>

namespace castlemist::ui {
namespace {
namespace np=castlemist::npc;
constexpr wchar_t kClass[]=L"CastlemistNpcBrowser";
enum : int { Scan=1, Scenes, Cancel, Mode, Query, Search, TextSlot, BankSlot, FindVoice,
             Open, Play, Stop, MainList, DetailList, NamedOnly };
struct Job {
    enum Kind { Catalog, Names, Text, Voice, Clip } kind=Catalog;
    std::atomic<bool> cancel{false},done{false};
    std::mutex mutex;
    std::wstring progress;
    std::string error;
    std::shared_ptr<np::Catalog> catalog;
    np::SpeciesNames names;
    np::TextResults text;
    np::VoiceResults voice;
    std::vector<uint8_t> clip;
    std::thread thread;
    ~Job(){cancel=true;if(thread.joinable())thread.join();}
};
struct Detail { np::AssetRef asset; int clip=-1; uint32_t scene_voice=0; };
struct Dialog {
    HWND hwnd=nullptr,main=nullptr,detail=nullptr,message=nullptr,query=nullptr,mode=nullptr,
         text_slot=nullptr,bank_slot=nullptr,caption=nullptr;
    std::shared_ptr<np::Catalog> catalog;
    np::TextResults text;
    np::VoiceResults voice;
    std::vector<Detail> details;
    std::unique_ptr<Job> job;
    bool updating=false,closing=false;
};
std::unique_ptr<Dialog> dialog;
std::wstring wide(const std::string& s){return core::from_ascii(s);}
std::wstring get_text(HWND h){std::wstring s(size_t(GetWindowTextLengthW(h))+1,L'\0');s.resize(size_t(GetWindowTextW(h,s.data(),int(s.size()))));return s;}
std::wstring lower(std::wstring s){if(!s.empty())CharLowerBuffW(s.data(),DWORD(s.size()));return s;}
std::wstring num(uint64_t v){return std::to_wstring(v);}
std::wstring id(uint32_t v){return v?num(v):L"-";}
int choice(HWND h){return int(SendMessageW(h,CB_GETCURSEL,0,0));}
bool text_mode(){return choice(dialog->mode)==1;}
void message(const std::wstring& s){SetWindowTextW(dialog->message,s.c_str());}
std::wstring labels(const np::Species& s){std::wstring out;for(auto& x:s.labels){if(!out.empty())out+=L"; ";out+=wide(x);if(out.size()>240){out.resize(240);out+=L"...";break;}}return out;}
std::wstring voices(const std::vector<uint32_t>& v){std::wstring s;for(auto x:v){if(!s.empty())s+=L", ";s+=num(x);if(s.size()>160){s+=L"...";break;}}return s;}
std::wstring token(uint64_t v){wchar_t s[32]{};swprintf(s,32,L"0x%016llX",static_cast<unsigned long long>(v));return s;}
const wchar_t* display_name(const np::Species& s,const np::SpeciesName& name){
    if(!name.text.empty())return name.text.c_str();
    if(name.locked)return L"[Name locked]";
    return s.name_text_id?L"[Name unavailable]":L"[No name]";
}
const std::wstring& model_hint(const np::Species& s){
    static const std::wstring empty;
    for(const auto& a:s.assets)if(a.kind=="MODL"){
        auto it=g_app->api.labels.find(a.base_id);
        if(it!=g_app->api.labels.end())return it->second;
    }
    return empty;
}
void setup_list(){
    auto& d=*dialog;
    ShowWindow(GetDlgItem(d.hwnd,NamedOnly),text_mode()?SW_HIDE:SW_SHOW);
    while(ListView_DeleteColumn(d.main,0)){}
    if(text_mode()){
        lv_add_col(d.main,0,L"Text ID",100);
        lv_add_col(d.main,1,L"Localized text",460);
        lv_add_col(d.main,2,L"Voice IDs",220);
        lv_add_col(d.main,3,L"Source File ID",110);
        lv_add_col(d.main,4,L"State",115);
        SetWindowTextW(d.caption,L"Search for a text ID, NPC text chat link or raw phrase. Select a hit to find its voice clips.\r\nA line of dialogue does not identify its speaker.");
        SendMessageW(d.query,EM_SETCUEBANNER,TRUE,reinterpret_cast<LPARAM>(L"Text ID, NPC text link, phrase or voice:ID"));
    }else{
        lv_add_col(d.main,0,L"NPC name",310);
        lv_add_col(d.main,1,L"Model hint",310);
        lv_add_col(d.main,2,L"UID",85);
        lv_add_col(d.main,3,L"Source File ID",110);
        lv_add_col(d.main,4,L"References",190);
        SetWindowTextW(d.caption,L"Names use the selected text slot. For locked names, use File > Load String Keys and rescan.\r\nEach row is a species definition. Several NPCs may share a model.");
        SendMessageW(d.query,EM_SETCUEBANNER,TRUE,reinterpret_cast<LPARAM>(L"NPC name, model hint, UID, GUID, label, File ID or asset type"));
    }
}
void add_detail(const np::AssetRef& a,const std::wstring& role,const std::wstring& info,const std::wstring& extra=L"",int clip=-1,uint32_t scene_voice=0){
    auto& d=*dialog; auto k=d.details.size();d.details.push_back({a,clip,scene_voice});
    lv_add_row(d.detail,LPARAM(k),role.c_str(),id(a.file_id).c_str(),id(a.base_id).c_str(),info.c_str(),extra.c_str());
}
void show_details(){
    auto& d=*dialog; if(d.updating)return;
    ListView_DeleteAllItems(d.detail);d.details.clear();
    const auto row=lv_selected_param(d.main);
    if(!d.catalog)return;
    if(!text_mode()){
        if(row<0 || size_t(row)>=d.catalog->species.size())return;
        const auto& s=d.catalog->species[size_t(row)];
        const auto& name=d.catalog->names.get(s.name_text_id);
        add_detail(s.source,L"Species source",L"UID "+num(s.uid)+L", data ID "+id(s.data_id),L"GUID "+wide(np::guid_hex(s.guid)));
        if(s.name_text_id)add_detail(name.source,L"NPC name",L"Text ID "+num(s.name_text_id),display_name(s,name));
        if(!s.labels.empty())add_detail(s.source,L"Internal labels",labels(s));
        for(auto& a:s.assets)add_detail(a,L"Direct asset",a.base_id?(a.kind.empty()?L"Unknown type":wide(a.kind)):L"Unresolved File ID");
        for(auto& r:s.scenes) {
            add_detail(r.source,L"Scene GUID match",L"Model token "+token(r.resource.model_token)+L"; variant "+token(r.resource.variant_token),L"Name token "+token(r.resource.name_token)+L"; scene text resources "+num(r.lines?r.lines->size():0));
        }
        std::set<uint32_t> seen; size_t lines=0; bool limited=false;
        for(auto& r:s.scenes) {
            if(!r.lines || !seen.insert(r.source.base_id).second)continue;
            for(auto& t:*r.lines) {
                if(lines>=500) {limited=true;break;}
                ++lines;
                add_detail(r.source,L"Scene line (unassigned)",L"Scene index "+num(t.index)+L"; Voice ID "+id(t.voice_id),t.inline_text,-1,t.voice_id);
            }
            if(limited)break;
        }
        if(limited)add_detail({},L"Scene line limit",L"First 500 lines shown; open scene for full preview.");
    }else{
        if(row>=0 && size_t(row)<d.text.rows.size()){
            const auto& r=d.text.rows[size_t(row)];
            add_detail(r.source,L"Text source",L"Text ID "+num(r.text_id),r.locked?L"Packed/locked - open STRS preview":r.text);
        }
    }
    for(size_t i=0;i<d.voice.rows.size();++i){auto& r=d.voice.rows[i];add_detail(r.source,L"Voice clip",L"Voice ID "+num(r.voice_id)+L" / record "+num(r.record),num(r.size)+L" bytes",int(i));}
}
void refresh(){
    auto& d=*dialog; d.updating=true; SendMessageW(d.main,WM_SETREDRAW,FALSE,0);
    ListView_DeleteAllItems(d.main); d.voice={};
    size_t named=0,locked=0;
    if(d.catalog && !text_mode()){
        struct Row { size_t index; const np::SpeciesName* name; const std::wstring* hint; };
        std::vector<Row> rows;
        const bool named_only=IsDlgButtonChecked(d.hwnd,NamedOnly)==BST_CHECKED;
        auto q=lower(get_text(d.query));
        const bool have_hints=g_app && g_app->index_loaded && g_app->dat_loaded &&
            np::current(*d.catalog,g_app->data_gw2.file_info.file_path);
        const std::wstring empty;
        for(size_t i=0;i<d.catalog->species.size();++i){
            const auto& s=d.catalog->species[i];
            const auto& name=d.catalog->names.get(s.name_text_id);
            if(named_only && name.text.empty())continue;
            const auto& hint=have_hints?model_hint(s):empty;
            bool match=q.empty()||lower(name.text).find(q)!=std::wstring::npos||
                lower(hint).find(q)!=std::wstring::npos||num(s.uid).find(q)!=std::wstring::npos||
                wide(np::guid_hex(s.guid)).find(q)!=std::wstring::npos||lower(labels(s)).find(q)!=std::wstring::npos;
            if(!match)for(auto& a:s.assets)if(num(a.file_id)==q||lower(wide(a.kind))==q){match=true;break;}
            if(!match)continue;
            if(!name.text.empty())++named;
            if(name.locked)++locked;
            rows.push_back({i,&name,&hint});
        }
        // Sort before applying the display limit. Preserve the catalog's
        // original index for selection, even for duplicate names.
        std::stable_sort(rows.begin(),rows.end(),[](const Row& a,const Row& b){
            const auto& x=a.name->text;
            const auto& y=b.name->text;
            if(x.empty()||y.empty())return !x.empty() && y.empty();
            return CompareStringOrdinal(x.c_str(),-1,y.c_str(),-1,TRUE)==CSTR_LESS_THAN;
        });
        const auto shown=std::min<size_t>(10000,rows.size());
        for(size_t j=0;j<shown;++j){
            const auto& row=rows[j];
            const auto& s=d.catalog->species[row.index];
            auto n=num(s.assets.size())+L" assets / "+num(s.scenes.size())+L" scenes";
            lv_add_row(d.main,LPARAM(row.index),display_name(s,*row.name),row.hint->c_str(),
                       num(s.uid).c_str(),id(s.source.file_id).c_str(),n.c_str());
        }
        message(num(rows.size())+L" species"+(rows.size()>shown?L" (first 10,000 shown)":L"")+
                L", "+num(named)+L" named, "+num(locked)+L" locked, skipped "+num(d.catalog->skipped+d.catalog->names.skipped)+
                L", unresolved "+num(d.catalog->unresolved)+L", unclassified "+num(d.catalog->unclassified)+
                L", unsupported scenes "+num(d.catalog->unsupported_scenes));
    } else if(d.catalog){
        for(size_t i=0;i<d.text.rows.size();++i){auto& r=d.text.rows[i];lv_add_row(d.main,LPARAM(i),num(r.text_id).c_str(),r.locked?L"[Packed / locked]":r.text.c_str(),voices(r.voice_ids).c_str(),id(r.source.file_id).c_str(),r.locked?L"Locked":L"Raw text");}
    }
    SendMessageW(d.main,WM_SETREDRAW,TRUE,0); InvalidateRect(d.main,nullptr,TRUE);
    d.updating=false;show_details();
}
void controls(bool busy){
    auto& d=*dialog;
    for(int i:{Scan,Scenes,Mode,Query,Search,TextSlot,BankSlot,FindVoice,Open,Play,NamedOnly})EnableWindow(GetDlgItem(d.hwnd,i),!busy);
    EnableWindow(d.main,!busy);EnableWindow(d.detail,!busy);EnableWindow(GetDlgItem(d.hwnd,Cancel),busy);
}
np::Progress progress(Job* j){return [j](const char* stage,size_t n,size_t total){std::lock_guard lock(j->mutex);j->progress=wide(stage)+(total?L" "+num(n)+L" / "+num(total):L"...");};}
template<class F> void start(Job::Kind kind,F run){
    auto& d=*dialog;if(d.job)return;d.job=std::make_unique<Job>();auto* j=d.job.get();j->kind=kind;controls(true);message(L"Working...");
    try{j->thread=std::thread([j,run=std::move(run)]{try{run(*j);}catch(const std::exception& e){j->error=e.what();}catch(...){j->error="Unknown worker failure";}j->done=true;});}
    catch(const std::exception& e){d.job.reset();controls(false);message(wide(e.what()));}
}
bool valid(){auto& d=*dialog;if(!d.catalog||!g_app||!g_app->dat_loaded||!np::current(*d.catalog,g_app->data_gw2.file_info.file_path)){message(L"Open the matching DAT and scan again. Keep GW2 closed.");return false;}return true;}
np::PackedTextReader packed_reader(){
    if(!skeys::keys_ready())return {};
    return skeys::decode_record_text;
}
void change_name_slot(){
    auto& d=*dialog;
    const auto c=d.catalog;
    int slot=choice(d.text_slot);
    if(!c || slot<0 || size_t(slot)==c->names.slot)return;
    if(valid()){
        start(Job::Names,[c,slot,reader=packed_reader()](Job& j){
            j.names=np::load_names(*c,size_t(slot),progress(&j),&j.cancel,reader);
        });
    }
    if(!d.job){
        d.text={};
        SendMessageW(d.text_slot,CB_SETCURSEL,c->names.slot,0);
    }
}
void scan(){
    if(!g_app||!g_app->dat_loaded||!g_app->index_loaded){message(L"Open Gw2.dat and its completed index first. Keep GW2 closed.");return;}
    auto path=g_app->data_gw2.file_info.file_path;auto index=std::filesystem::path(db::index_path());
    bool scenes=IsDlgButtonChecked(dialog->hwnd,Scenes)==BST_CHECKED;
    start(Job::Catalog,[path,index,scenes,reader=packed_reader()](Job& j){
        j.catalog=std::make_shared<np::Catalog>(np::scan(path,index,scenes,progress(&j),&j.cancel,reader));
    });
}
void search(){
    auto& d=*dialog;if(!valid())return;
    if(!text_mode()){refresh();return;}
    int slot=choice(d.text_slot);if(slot<0){message(L"No unambiguous txtm manifest available.");return;}
    auto q=get_text(d.query);
    if(q.rfind(L"[&",0)==0){auto link=chat::decode(core::to_ansi(q));if(!link.ok||link.header!=3){message(L"Only NPC text chat links (0x03) can be searched here.");return;}q=num(link.primary_id);}
    auto c=d.catalog;
    start(Job::Text,[c,slot,q](Job& j){j.text=np::search_text(*c,size_t(slot),q,progress(&j),&j.cancel);});
}
void find_voice(){
    auto& d=*dialog;if(!valid())return;
    int slot=choice(d.bank_slot);if(slot<0){message(L"No ABIX bank slots found.");return;}
    std::vector<uint32_t> ids;auto q=lower(get_text(d.query));
    if(!text_mode()) {
        auto selected=lv_selected_param(d.detail);
        if(selected>=0 && size_t(selected)<d.details.size() && d.details[size_t(selected)].scene_voice)ids.push_back(d.details[size_t(selected)].scene_voice);
        else {message(L"Select an unassigned scene line with a Voice ID, or switch to Text / Voice.");return;}
    } else if(q.rfind(L"voice:",0)==0){
        auto s=q.substr(6);if(s.empty()||!std::all_of(s.begin(),s.end(),[](auto c){return c>=L'0'&&c<=L'9';})){message(L"Use voice:12345 for a direct Voice ID lookup.");return;}
        try{auto n=std::stoull(s);if(!n||n>UINT32_MAX)throw std::out_of_range("voice");ids.push_back(uint32_t(n));}catch(...){message(L"Invalid Voice ID.");return;}
    }else{auto row=lv_selected_param(d.main);if(row>=0&&size_t(row)<d.text.rows.size())ids=d.text.rows[size_t(row)].voice_ids;}
    if(ids.empty()){message(L"Select a text result with a Voice ID, or enter voice:12345.");return;}
    auto c=d.catalog;start(Job::Voice,[c,slot,ids](Job& j){j.voice=np::find_voice(*c,size_t(slot),ids,progress(&j),&j.cancel);});
}
const Detail* selected_detail(){auto& d=*dialog;auto i=lv_selected_param(d.detail);return i>=0&&size_t(i)<d.details.size()?&d.details[size_t(i)]:nullptr;}
void open(){
    if(!valid())return;auto r=selected_detail();if(!r||!r->asset.base_id){message(L"Select a resolved source or asset row.");return;}
    auto& a=r->asset;auto& dat=g_app->data_gw2;
    if(a.base_id>dat.mft_data_list.size()||(a.file_id&&get_by_base_id(dat,a.file_id)!=a.base_id)){message(L"Main archive does not match this asset; reopen and rescan.");return;}
    if(a.file_id)cl_open_fid(a.file_id);
    mft::set_filter(g_app->hwnd_list,{a.base_id});mft::select_row(g_app->hwnd_list,0);
}
void play(){
    auto& d=*dialog;if(!valid())return;auto r=selected_detail();if(!r||r->clip<0||size_t(r->clip)>=d.voice.rows.size()){message(L"Select a resolved voice clip.");return;}
    auto c=d.catalog;auto hit=d.voice.rows[size_t(r->clip)];
    start(Job::Clip,[c,hit](Job& j){j.clip=np::load_clip(*c,hit);});
}
void slots(HWND combo,size_t n,const wchar_t* prefix){SendMessageW(combo,CB_RESETCONTENT,0,0);for(size_t i=0;i<n;++i){auto s=std::wstring(prefix)+num(i);SendMessageW(combo,CB_ADDSTRING,0,reinterpret_cast<LPARAM>(s.c_str()));}if(n)SendMessageW(combo,CB_SETCURSEL,0,0);}
void poll(){
    auto& d=*dialog;if(!d.job)return;auto& j=*d.job;
    if(!j.done){std::lock_guard lock(j.mutex);if(!j.progress.empty()&&!j.cancel)message(j.progress);return;}
    if(j.thread.joinable())j.thread.join();if(d.closing){DestroyWindow(d.hwnd);return;}
    if(j.cancel)message(L"Cancelled.");else if(!j.error.empty())message(L"NPC browser: "+wide(j.error));
    else if(j.kind==Job::Catalog){
        d.catalog=std::move(j.catalog);d.text={};d.voice={};slots(d.text_slot,d.catalog->manifest.languages.size(),L"Text slot ");slots(d.bank_slot,d.catalog->banks.size(),L"Bank slot ");
        SendMessageW(d.mode,CB_SETCURSEL,0,0);SetWindowTextW(d.query,L"");setup_list();refresh();
        if(d.catalog->ambiguous_manifest)message(L"Conflicting text manifests. NPC names and text search are unavailable.");
        else if(!d.catalog->manifest.span)message(L"No text manifest found. NPC names and text search are unavailable.");
    }else if(j.kind==Job::Names){
        d.catalog->names=std::move(j.names);refresh();
    }else if(j.kind==Job::Text){d.text=std::move(j.text);refresh();message(L"Text hits "+num(d.text.rows.size())+(d.text.limited?L" (limit reached)":L"")+L"; packed/locked slots seen "+num(d.text.locked)+L", skipped files "+num(d.text.skipped)+L". Speaker not inferred.");}
    else if(j.kind==Job::Voice){d.voice=std::move(j.voice);show_details();message(L"Voice clips "+num(d.voice.rows.size())+(d.voice.limited?L" (limit reached)":L"")+L"; skipped banks "+num(d.voice.skipped)+L". Bank slot language is unverified.");}
    else if(j.kind==Job::Clip){if(valid())message(snd::play(j.clip.data(),j.clip.size())?L"Playing selected clip (shared audio player).":L"Audio codec could not be decoded.");}
    if(j.kind==Job::Names && (j.cancel || !j.error.empty())){
        d.text={};
        SendMessageW(d.text_slot,CB_SETCURSEL,d.catalog->names.slot,0);
    }
    d.job.reset();controls(false);
}
void layout(int w,int h){
    auto& d=*dialog;auto move=[&](int i,int x,int y,int a,int b){if(auto c=GetDlgItem(d.hwnd,i))MoveWindow(c,x,y,a,b,TRUE);};
    move(Scan,10,10,150,26);move(Scenes,170,10,205,26);move(Cancel,385,10,88,26);move(Mode,10,44,175,180);move(Query,195,44,w-310,25);move(Search,w-105,44,95,25);
    move(TextSlot,10,77,150,180);move(BankSlot,170,77,150,180);move(FindVoice,330,77,130,25);move(NamedOnly,475,77,130,25);
    if(d.caption)MoveWindow(d.caption,10,110,w-20,42,TRUE);int mh=std::max(100,(h-225)*3/5);
    move(MainList,10,153,w-20,mh);move(DetailList,10,161+mh,w-20,std::max(65,h-226-mh));
    move(Open,10,h-58,125,26);move(Play,145,h-58,110,26);move(Stop,265,h-58,80,26);if(d.message)MoveWindow(d.message,10,h-28,w-20,25,TRUE);
}
LRESULT CALLBACK proc(HWND hwnd,UINT msg,WPARAM wp,LPARAM lp){
    switch(msg){
    case WM_SIZE:if(dialog)layout(LOWORD(lp),HIWORD(lp));return 0;
    case WM_GETMINMAXINFO:reinterpret_cast<MINMAXINFO*>(lp)->ptMinTrackSize={800,610};return 0;
    case WM_COMMAND:if(dialog){auto& d=*dialog;if(LOWORD(wp)==Cancel){if(d.job){d.job->cancel=true;message(L"Cancelling after current archive read...");}return 0;}if(LOWORD(wp)==Stop){snd::stop();return 0;}if(d.job)return 0;
        switch(LOWORD(wp)){
        case Scan:scan();return 0;case Search:search();return 0;case FindVoice:find_voice();return 0;case Open:open();return 0;case Play:play();return 0;
        case NamedOnly:if(HIWORD(wp)==BN_CLICKED)refresh();return 0;
        case Mode:if(HIWORD(wp)==CBN_SELCHANGE){
            SetWindowTextW(d.query,L"");setup_list();refresh();
            if(text_mode())message(L"Enter text ID, NPC text chat link or raw substring. Select a hit, then Find voice.");
            else change_name_slot();
        }return 0;
        case BankSlot:if(HIWORD(wp)==CBN_SELCHANGE){d.voice={};show_details();}return 0;
        case TextSlot:if(HIWORD(wp)==CBN_SELCHANGE){
            d.text={};
            if(text_mode())refresh();else change_name_slot();
        }return 0;
        }}break;
    case WM_NOTIFY:if(dialog){auto* n=reinterpret_cast<NMHDR*>(lp);auto& d=*dialog;
        if(n->hwndFrom==d.main&&n->code==LVN_ITEMCHANGED&&!d.updating&&!d.job){auto* change=reinterpret_cast<NMLISTVIEW*>(lp);if((change->uOldState^change->uNewState)&LVIS_SELECTED){d.voice={};show_details();}return 0;}
        if(n->hwndFrom==d.detail&&n->code==NM_DBLCLK&&!d.job){open();return 0;}}
        break;
    case WM_TIMER:if(wp==1&&dialog){poll();return 0;}break;
    case WM_CLOSE:if(dialog&&dialog->job){dialog->closing=true;dialog->job->cancel=true;message(L"Cancelling before close...");return 0;}DestroyWindow(hwnd);return 0;
    case WM_DESTROY:KillTimer(hwnd,1);dialog.reset();return 0;
    }return DefWindowProcW(hwnd,msg,wp,lp);
}
} // namespace
void open_npc_browser(HWND owner){
    if(dialog){SetForegroundWindow(dialog->hwnd);return;}
    static bool registered=false;if(!registered){WNDCLASSW wc{};wc.lpfnWndProc=proc;wc.hInstance=g_hinstance;wc.hCursor=LoadCursorW(nullptr,IDC_ARROW);wc.hbrBackground=reinterpret_cast<HBRUSH>(COLOR_BTNFACE+1);wc.lpszClassName=kClass;if(!RegisterClassW(&wc))return;registered=true;}
    auto hwnd=CreateWindowExW(WS_EX_TOOLWINDOW,kClass,L"NPC Browser - Species and Dialogue",WS_OVERLAPPEDWINDOW,CW_USEDEFAULT,CW_USEDEFAULT,1090,790,owner,nullptr,g_hinstance,nullptr);if(!hwnd)return;
    dialog=std::make_unique<Dialog>();auto& d=*dialog;d.hwnd=hwnd;
    auto mk=[&](const wchar_t* cls,const wchar_t* label,DWORD style,int id=0){auto h=CreateWindowExW(0,cls,label,WS_CHILD|WS_VISIBLE|style,0,0,100,25,hwnd,reinterpret_cast<HMENU>(INT_PTR(id)),g_hinstance,nullptr);SendMessageW(h,WM_SETFONT,reinterpret_cast<WPARAM>(GetStockObject(DEFAULT_GUI_FONT)),TRUE);return h;};
    mk(L"BUTTON",L"Scan current DAT",BS_PUSHBUTTON,Scan);mk(L"BUTTON",L"Include cinematic GUID matches",BS_AUTOCHECKBOX,Scenes);mk(L"BUTTON",L"Cancel",BS_PUSHBUTTON,Cancel);
    d.mode=mk(L"COMBOBOX",L"",CBS_DROPDOWNLIST|WS_VSCROLL,Mode);for(auto s:{L"Species / Assets",L"Text / Voice"})SendMessageW(d.mode,CB_ADDSTRING,0,reinterpret_cast<LPARAM>(s));SendMessageW(d.mode,CB_SETCURSEL,0,0);
    d.query=mk(L"EDIT",L"",WS_BORDER|ES_AUTOHSCROLL,Query);SendMessageW(d.query,EM_SETLIMITTEXT,512,0);mk(L"BUTTON",L"Search / Filter",BS_PUSHBUTTON,Search);
    d.text_slot=mk(L"COMBOBOX",L"",CBS_DROPDOWNLIST|WS_VSCROLL,TextSlot);d.bank_slot=mk(L"COMBOBOX",L"",CBS_DROPDOWNLIST|WS_VSCROLL,BankSlot);mk(L"BUTTON",L"Find voice",BS_PUSHBUTTON,FindVoice);
    mk(L"BUTTON",L"Named only",BS_AUTOCHECKBOX,NamedOnly);
    d.caption=mk(L"STATIC",L"",SS_LEFT);
    d.main=mk(WC_LISTVIEWW,L"",WS_BORDER|LVS_REPORT|LVS_SINGLESEL|LVS_SHOWSELALWAYS,MainList);d.detail=mk(WC_LISTVIEWW,L"",WS_BORDER|LVS_REPORT|LVS_SINGLESEL|LVS_SHOWSELALWAYS,DetailList);
    for(auto h:{d.main,d.detail})ListView_SetExtendedListViewStyle(h,LVS_EX_FULLROWSELECT|LVS_EX_DOUBLEBUFFER|LVS_EX_GRIDLINES);
    setup_list();
    lv_add_col(d.detail,0,L"Relationship",140);lv_add_col(d.detail,1,L"File ID",100);lv_add_col(d.detail,2,L"Base ID",100);lv_add_col(d.detail,3,L"Type / Details",300);lv_add_col(d.detail,4,L"Additional data",430);
    mk(L"BUTTON",L"Open selected",BS_PUSHBUTTON,Open);mk(L"BUTTON",L"Play clip",BS_PUSHBUTTON,Play);mk(L"BUTTON",L"Stop audio",BS_PUSHBUTTON,Stop);
    d.message=mk(L"STATIC",L"Scan a complete current index. Optional cinematic matching may take longer.",SS_LEFT);
    RECT rc{};GetClientRect(hwnd,&rc);layout(rc.right,rc.bottom);controls(false);if(!SetTimer(hwnd,1,200,nullptr)){DestroyWindow(hwnd);return;}ShowWindow(hwnd,SW_SHOW);
}
void close_npc_browser(){if(dialog&&dialog->hwnd)DestroyWindow(dialog->hwnd);}
} // namespace castlemist::ui
