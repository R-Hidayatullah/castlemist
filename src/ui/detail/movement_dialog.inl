// The modal host borrows the actual paper doll surface. Its editor, rig,
// equipment and camera stay alive while the movement preview is open.
struct MovementDialog {
    HWND surface = nullptr, parent = nullptr;
    RECT previous{};
    SIZE minimum{};
    int left = 0, clip = -2, side = -1;
    std::wstring meters, hints;
    std::string mountClip;
    std::unordered_map<uint32_t,bool> samples;
    unsigned variation = 0;
    int skill = 0;
    ULONGLONG lastTick = 0;
    int quick[4] = {-1,-1,-1,-1};
    POINT mouse{};
    bool orbit = false, steer = false, turned = false, autoRun = false;
    bool dodge = false, jump = false, glide = false, sound = true;
    WPARAM lastKey = 0;
    ULONGLONG lastPress = 0;
    std::atomic<bool> cancel = false;
    std::future<extract::ExplorerData> loading;
    std::optional<extract::ExplorerData>* cache = nullptr;
    ExplorerLists lists;
    std::vector<ExplorerChoice> emotes;
    int propSource = 0;
};

struct ModelControl {
    view::Companion type;
    int combo, button, search, count, modelOnly;
    uint32_t initial;
    const wchar_t* add;
    const wchar_t* remove;
};
constexpr ModelControl modelControls[] = {
    {view::Companion::Mount,IDC_MOVE_MOUNT,IDC_MOVE_RIDE,IDC_MOVE_FIND_MOUNT,IDC_MOVE_COUNT_MOUNT,
     IDC_MOVE_MOUNT_ONLY,1749836,L"Ride",L"Dismount"},
    {view::Companion::Mini,IDC_MOVE_MINI,IDC_MOVE_FOLLOW,IDC_MOVE_FIND_MINI,IDC_MOVE_COUNT_MINI,
     0,26096,L"Add",L"Remove"},
    {view::Companion::Chair,IDC_MOVE_CHAIR,IDC_MOVE_SIT,IDC_MOVE_FIND_NOVELTY,IDC_MOVE_COUNT_NOVELTY,
     IDC_MOVE_NOVELTY_ONLY,70005,L"Use",L"Stand"}
};

view::Companion activeType(const ModelControl& c, const MovementDialog& state) {
    return state.propSource==c.combo ? view::Companion::Prop : c.type;
}

bool modelOnly(HWND dlg, const ModelControl& c) {
    return c.modelOnly && IsDlgButtonChecked(dlg,c.modelOnly)==BST_CHECKED;
}

void filterExplorer(HWND dlg, int search, int combo, const std::vector<ExplorerChoice>& rows,
                    int count = 0, uint32_t initial = 0) {
    wchar_t text[129]{};
    GetDlgItemTextW(dlg,search,text,int(std::size(text)));
    std::wstring query = text;
    HWND list = GetDlgItem(dlg,combo);
    SendMessageW(list,WM_SETREDRAW,FALSE,0);
    SendMessageW(list,CB_RESETCONTENT,0,0);
    const auto exact = query.empty() ? initial : characterLookup(query).id;
    int best = -1, priority = -1, shown = 0;
    for (const auto& entry : rows) {
        if (!entry.matches(query)) continue;
        auto index = SendMessageW(list,CB_ADDSTRING,0,reinterpret_cast<LPARAM>(entry.label.c_str()));
        if (index<0) continue;
        SendMessageW(list,CB_SETITEMDATA,index,reinterpret_cast<LPARAM>(&entry));
        const int score = entry.priority(query,count ? exact : 0);
        if (score>priority) {
            best = int(index);
            priority = score;
        }
        ++shown;
    }
    SendMessageW(list,CB_SETCURSEL,best,0);
    SendMessageW(list,WM_SETREDRAW,TRUE,0);
    InvalidateRect(list,nullptr,TRUE);
    if (count) {
        auto label = std::to_wstring(shown)+L" / "+std::to_wstring(rows.size());
        SetDlgItemTextW(dlg,count,label.c_str());
    } else EnableWindow(GetDlgItem(dlg,IDC_EMOTES),shown>0);
}

const ExplorerChoice* selectedChoice(HWND dlg, int combo) {
    auto index = SendDlgItemMessageW(dlg,combo,CB_GETCURSEL,0,0);
    if (index==CB_ERR) return nullptr;
    auto data = SendDlgItemMessageW(dlg,combo,CB_GETITEMDATA,index,0);
    return data==CB_ERR ? nullptr : reinterpret_cast<const ExplorerChoice*>(data);
}

void finishExplorer(HWND dlg, MovementDialog& state) {
    auto& cache = *state.cache;
    if (state.loading.valid()) {
        try { cache = state.loading.get(); }
        catch (const std::exception&) { cache.reset(); }
    }
    state.lists = cache ? explorerLists(cache->catalog,g_app->api,cache->names)
                        : explorerLists({},g_app->api,{});
    for (size_t i=0; i<std::size(modelControls); ++i) {
        const auto& c = modelControls[i];
        filterExplorer(dlg,c.search,c.combo,state.lists[i],c.count,c.initial);
        EnableWindow(GetDlgItem(dlg,c.combo),TRUE);
        EnableWindow(GetDlgItem(dlg,c.button),TRUE);
    }
    if (!cache || cache->catalog.missing_packs)
        SetDlgItemTextW(dlg,IDC_MOVE_MESSAGE,L"Some content packs are unavailable. You can still enter a model file ID.");
}

// Short, non-looping variants from the local movement (13211) and weapon
// (9235) AMSP banks. Each ASND is loaded once per Explore session.
void movementSound(MovementDialog& state, view::MovementCue cue) {
    using enum view::MovementCue;
    if (!state.sound || cue == Quiet) return;
    uint32_t file = 0;
    const auto variant = state.variation++ % 3;
    switch (cue) {
    case Step: file = 11813+variant; break;
    case Paw: file = 12052+variant; break;
    case Jump: file = 12322+variant; break;
    case Land: file = 9721+variant; break;
    case Splash: file = 10051+variant; break;
    case Stroke: file = 11074+variant; break;
    case Flap: file = 12751+variant; break;
    case Glide: file = 13059+variant; break;
    case Dash: file = 9100+variant; break;
    case Strike: file = 618548+variant; break;
    case Slide: file = 9591+variant; break;
    default: return;
    }
    auto [it,added] = state.samples.try_emplace(file,false);
    if (added) {
        auto& dat = g_app->data_gw2;
        const auto base = get_by_base_id(dat,file);
        try {
            if (base && base <= dat.mft_data_list.size()) {
                auto entry = extract_entry(dat,base-1);
                for (auto& sound : entry.audio_clips)
                    if ((it->second = snd::load_cue(file,sound.data.data(),sound.data.size()))) break;
            }
        } catch (const std::exception&) { /* Missing optional cue on a partial archive. */ }
    }
    if (it->second) snd::play_cue(file);
}

const wchar_t* movementHints(const view::MovementStatus& status) {
    using enum view::MountKind;
    switch (status.mount) {
    case Raptor: return L"Raptor    V  Long leap\n5  Engage and dismount";
    case Springer: return L"Springer    Hold Space, release to jump\n5  Cannonball and dismount";
    case Jackal: return L"Jackal    V  Blink in travel direction\n5  Engage and dismount";
    case Warclaw: return L"Warclaw    Space / V  Chain leaps\n5  Engage    6  Dig    7  Pull";
    case Beetle: return L"Beetle    V  Boost    Ctrl  Drift\n5  Engage    6 / 7  Tricks";
    case Skimmer: return L"Skimmer    Space  Hover / rise    V  Roll\n5  Engage    6  Shoot    7  Twist";
    case Griffon: return L"Griffon    Space  Flap / pull up    Ctrl  Dive\n5  Engage and dismount";
    case Skyscale: return L"Skyscale    Space  Climb    V  Roll\nCtrl  Descend    5  Engage    6  Breathe fire";
    case Turtle: return L"Siege Turtle    Hold Space for jets\n5  Slam    6 / 7  Cannons";
    default: if (!status.mountClip.empty()) return L"Space  Jump    Shift  Walk\n5  Engage and dismount";
        return status.gliding ? L"G or Space  Fold glider    V  Boost\nW  Fast    S  Slow    Ctrl  Descend" :
        L"V  Dodge    G or Space in air  Glide\n5  Strike    6  Spin    7  Kick";
    }
}

void movementLabels(HWND dlg, MovementDialog& state) {
    const auto status = view::movement_status();
    if (state.clip != view::current_animation() || state.side != status.sideClip || state.mountClip != status.mountClip) {
        state.mountClip = status.mountClip;
        state.clip = view::current_animation();
        state.side = status.sideClip;
        auto name = [](int index) {
            auto s = core::from_ascii(view::animation_name(index));
            s.erase(std::remove(s.begin(),s.end(),L' '),s.end());
            return s;
        };
        auto label = L"Clip   " + name(state.clip);
        if (!status.mountClip.empty()) {
            auto mount = core::from_ascii(status.mountClip);
            std::erase(mount,L' ');
            label = L"Mount   " + mount;
        }
        if (state.side >= 0) label += L" + " + name(state.side);
        SetDlgItemTextW(dlg,IDC_MOVE_CLIP,label.c_str());
    }
    auto label = L"Endurance   " + std::to_wstring(status.endurance) + L" / 100";
    if (status.depth) label += L"     Depth   " + std::to_wstring(status.depth);
    else if (status.mount == view::MountKind::Springer) label += L"     Charge   " + std::to_wstring(status.charge)+L"%";
    else if (status.lift < 100) label += L"     Lift   " + std::to_wstring(status.lift)+L"%";
    else if (status.mountClip.empty()) label += L"     Dodges   " + std::to_wstring(status.endurance/50);
    if (state.meters != label) {
        state.meters = label;
        SetDlgItemTextW(dlg,IDC_MOVE_ENDURANCE,state.meters.c_str());
    }
    if (state.hints != movementHints(status)) {
        state.hints = movementHints(status);
        SetDlgItemTextW(dlg,IDC_MOVE_SKILLS,state.hints.c_str());
    }
    if (state.loading.valid()) return;
    for (auto& c : modelControls) {
        const auto type = activeType(c,state);
        const bool active = view::companion_file(type) != 0;
        if (bool(IsWindowEnabled(GetDlgItem(dlg,c.combo))) == active) {
            EnableWindow(GetDlgItem(dlg,c.combo),!active);
            EnableWindow(GetDlgItem(dlg,c.search),!active);
            if (c.modelOnly) EnableWindow(GetDlgItem(dlg,c.modelOnly),!active);
            const auto add = modelOnly(dlg,c) ? L"Show" : c.add;
            SetDlgItemTextW(dlg,c.button,!active ? add : type==view::Companion::Prop ? L"Hide" : c.remove);
        }
    }
}

LRESULT CALLBACK movementKeys(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR, DWORD_PTR data) {
    auto& state = *reinterpret_cast<MovementDialog*>(data);
    switch (msg) {
    case WM_GETDLGCODE:
        if (wp == VK_SPACE || (wp >= VK_LEFT && wp <= VK_DOWN)) return DLGC_WANTMESSAGE;
        break;
    case WM_KEYDOWN:
        if (lp & (1<<30)) return 0;
        if (wp >= '1' && wp <= '4')
            SendMessageW(GetParent(hwnd),WM_COMMAND,IDC_MOVE_EMOTE_FIRST+wp-'1',0);
        if (wp == 'R' || wp == VK_NUMLOCK) state.autoRun = !state.autoRun;
        if (wp == 'V') state.dodge = true;
        if (wp == 'G') state.glide = true;
        if (wp >= '5' && wp <= '7') state.skill = int(wp-'4');
        if (wp == '8') {
            auto dlg = GetParent(hwnd);
            auto choice = selectedChoice(dlg,IDC_MOVE_EMOTE_LIST);
            if (choice && view::skill_kind(int(choice->id)) != view::SkillKind::None)
                SendMessageW(dlg,WM_COMMAND,IDC_EMOTES,0);
        }
        if (wp == VK_SPACE) state.jump = true;
        if (wp == 'W' || wp == 'S' || wp == 'A' || wp == 'D' || (wp >= VK_LEFT && wp <= VK_DOWN)) {
            if (wp == 'W' || wp == 'S' || wp == VK_UP || wp == VK_DOWN) state.autoRun = false;
            const auto now = GetTickCount64();
            if (wp == state.lastKey && now-state.lastPress <= 250) {
                state.dodge = true;
                state.lastKey = 0;
            } else state.lastKey = wp;
            state.lastPress = now;
        }
        break;
    case WM_LBUTTONDOWN:
    case WM_LBUTTONDBLCLK:
    case WM_RBUTTONDOWN:
    case WM_RBUTTONDBLCLK:
        SetFocus(hwnd);
        // Recapturing the same surface can deliver WM_CAPTURECHANGED and
        // clear the first button while the second is being pressed.
        if (GetCapture() != hwnd) SetCapture(hwnd);
        state.orbit = (wp & MK_LBUTTON) != 0;
        state.steer = (wp & MK_RBUTTON) != 0;
        state.mouse = {GET_X_LPARAM(lp),GET_Y_LPARAM(lp)};
        return 0;
    case WM_MOUSEMOVE:
        if (state.orbit || state.steer) {
            POINT cursor{GET_X_LPARAM(lp),GET_Y_LPARAM(lp)};
            const float scale = state.steer ? -.006f : .006f;
            view::orbit((cursor.x-state.mouse.x)*scale,(cursor.y-state.mouse.y)*scale);
            state.mouse = cursor;
            state.turned |= state.steer;
        }
        return 0;
    case WM_LBUTTONUP:
    case WM_RBUTTONUP:
        if (msg == WM_LBUTTONUP) state.orbit = false;
        else state.steer = false;
        if (!state.orbit && !state.steer && GetCapture() == hwnd) ReleaseCapture();
        return 0;
    case WM_CAPTURECHANGED:
        state.orbit = state.steer = false;
        break;
    case WM_KILLFOCUS:
        if (GetCapture() == hwnd) ReleaseCapture();
        state.turned = state.autoRun = state.dodge = state.jump = state.glide = false;
        state.skill = 0;
        state.lastKey = 0;
        break;
    }
    return DefSubclassProc(hwnd,msg,wp,lp);
}

void resizeMovement(HWND dlg, const MovementDialog& state) {
    RECT r{};
    GetClientRect(dlg,&r);
    MoveWindow(state.surface,state.left,0,std::max(1L,r.right-state.left),std::max(1L,r.bottom),TRUE);
}

INT_PTR CALLBACK movementProc(HWND dlg, UINT msg, WPARAM wp, LPARAM lp) {
    if (auto brush = editorColors(msg,wp)) return brush;
    auto* state = reinterpret_cast<MovementDialog*>(GetWindowLongPtrW(dlg,DWLP_USER));
    if (msg == WM_INITDIALOG) {
        state = reinterpret_cast<MovementDialog*>(lp);
        SetWindowLongPtrW(dlg,DWLP_USER,lp);
        RECT box{};
        GetWindowRect(dlg,&box);
        state->minimum = {box.right-box.left,box.bottom-box.top};
        auto marker = GetDlgItem(dlg,IDC_MOVE_VIEW);
        GetWindowRect(marker,&box);
        MapWindowPoints(nullptr,dlg,reinterpret_cast<POINT*>(&box),2);
        state->left = box.left;
        ShowWindow(marker,SW_HIDE);
        CheckDlgButton(dlg,IDC_MOVE_SOUND,BST_CHECKED);
        auto prepare = [&](int search, int combo, const wchar_t* hint) {
            SendDlgItemMessageW(dlg,search,EM_SETLIMITTEXT,128,0);
            SendDlgItemMessageW(dlg,search,EM_SETCUEBANNER,TRUE,reinterpret_cast<LPARAM>(hint));
            SendDlgItemMessageW(dlg,combo,CB_SETDROPPEDWIDTH,state->left*2,0);
            SendDlgItemMessageW(dlg,combo,CB_LIMITTEXT,256,0);
        };
        for (auto& c : modelControls) {
            prepare(c.search,c.combo,L"Search by name, #ID or model file ID");
            SetDlgItemTextW(dlg,c.count,L"Loading...");
            EnableWindow(GetDlgItem(dlg,c.combo),FALSE);
            EnableWindow(GetDlgItem(dlg,c.button),FALSE);
        }
        if (!*state->cache) {
            try {
                state->loading = std::async(std::launch::async,extract::load_explorer_catalog,
                    g_app->data_gw2.file_info.file_path,std::cref(state->cancel));
            } catch (const std::system_error&) { /* keep custom file IDs available */ }
        }
        if (!state->loading.valid()) finishExplorer(dlg,*state);
        prepare(IDC_MOVE_FIND_EMOTE,IDC_MOVE_EMOTE_LIST,L"Search emotes or skills");
        for (const auto& [label,clip] : emoteClips(extract::emote_tokens(g_app->data_gw2),
                                                   view::animation_count(),view::animation_name))
            state->emotes.push_back({core::from_ascii(label),0,uint32_t(clip)});
        for (int i=0; i<view::animation_count(); ++i) {
            const auto kind = view::skill_kind(i);
            if (kind == view::SkillKind::None || !(view::animation_duration(i)>0)) continue;
            auto clip = core::from_ascii(view::animation_name(i));
            std::erase(clip,L' ');
            const wchar_t* group = kind == view::SkillKind::Water ? L"Water" :
                                   kind == view::SkillKind::Cast ? L"Cast" : L"Attack";
            state->emotes.push_back({std::wstring(L"Skill / ")+group+L"  "+clip,0,uint32_t(i)});
        }
        filterExplorer(dlg,IDC_MOVE_FIND_EMOTE,IDC_MOVE_EMOTE_LIST,state->emotes);
        SetDlgItemTextW(dlg,IDC_MOVE_MATERIAL,view::movement_status().gameTerrain ?
            L"Game 1:1 shaders   /   Character and terrain" :
            L"Game 1:1 character   /   Fallback terrain");
        constexpr const char* shortcuts[] = {"ugesit08","ugelaugh","ugewave","ugedance08"};
        for (int j=0; j<4; ++j) {
            for (int i=0; i<view::animation_count(); ++i) {
                std::string clip = view::animation_name(i);
                clip.erase(clip.find_last_not_of(' ')+1);
                if (lstrcmpiA(clip.c_str(),shortcuts[j]) == 0) { state->quick[j]=i; break; }
            }
            EnableWindow(GetDlgItem(dlg,IDC_MOVE_EMOTE_FIRST+j),state->quick[j]>=0);
        }
        auto surface = state->surface;
        ShowWindow(surface,SW_HIDE);
        if (!SetParent(surface,dlg)) {
            ShowWindow(surface,SW_SHOW);
            EndDialog(dlg,-1);
            return TRUE;
        }
        refresh_theme(dlg);
        resizeMovement(dlg,*state);
        SetWindowSubclass(surface,movementKeys,1,reinterpret_cast<DWORD_PTR>(state));
        ShowWindow(surface,SW_SHOW);
        view::refresh_paper_doll_surface();
        movementLabels(dlg,*state);
        SetTimer(dlg,1,16,nullptr);
        SetFocus(surface);
        return FALSE;
    }
    if (!state) return FALSE;
    switch (msg) {
    case WM_GETMINMAXINFO:
        reinterpret_cast<MINMAXINFO*>(lp)->ptMinTrackSize = {state->minimum.cx,state->minimum.cy};
        return TRUE;
    case WM_SIZE:
        if (wp != SIZE_MINIMIZED) resizeMovement(dlg,*state);
        return TRUE;
    case WM_TIMER: {
        if (wp != 1) return FALSE;
        if (state->loading.valid() && state->loading.wait_for(std::chrono::seconds(0))==std::future_status::ready)
            finishExplorer(dlg,*state);
        const auto now = GetTickCount64();
        const float dt = state->lastTick ? std::min(.1f,float(now-state->lastTick)*.001f) : 0.f;
        state->lastTick = now;
        if (GetForegroundWindow() != dlg || IsIconic(dlg)) return TRUE;
        view::MovementInput input;
        if (GetFocus() == state->surface) {
            auto held = [](int key) { return (GetAsyncKeyState(key)&0x8000) != 0; };
            input.steer = state->steer || state->turned;
            input.freeLook = state->orbit && !input.steer;
            const bool run = state->autoRun || (state->orbit && state->steer);
            input.forward = float(run || held('W') || held(VK_UP))-float(held('S') || held(VK_DOWN));
            input.right = float(held('D') || held(VK_RIGHT))-float(held('A') || held(VK_LEFT));
            input.turn = float(held('E'))-float(held('Q'));
            if (input.steer) input.right = std::clamp(input.right+input.turn,-1.f,1.f);
            input.walk = held(VK_SHIFT);
            input.combat = held('C');
            input.jump = state->jump || held(VK_SPACE);
            input.dodge = state->dodge || held('V');
            input.dive = held(VK_CONTROL) || held('X');
            input.glide = state->glide;
            input.skill = state->skill;
            if (dt > 0) {
                state->turned = state->jump = state->dodge = state->glide = false;
                state->skill = 0;
            }
        }
        view::move_character(input,dt);
        if (dt > 0) movementSound(*state,view::movement_status().cue);
        movementLabels(dlg,*state);
        InvalidateRect(state->surface,nullptr,FALSE);
        return TRUE;
    }
    case WM_COMMAND: {
        const int id = LOWORD(wp);
        if (id == IDCANCEL) { EndDialog(dlg,0); return TRUE; }
        if (HIWORD(wp)==EN_CHANGE) {
            if (id==IDC_MOVE_FIND_EMOTE) {
                filterExplorer(dlg,id,IDC_MOVE_EMOTE_LIST,state->emotes);
                return TRUE;
            }
            for (size_t i=0; i<std::size(modelControls); ++i) {
                const auto& c = modelControls[i];
                if (id!=c.search) continue;
                if (!state->loading.valid()) filterExplorer(dlg,id,c.combo,state->lists[i],c.count,c.initial);
                return TRUE;
            }
        }
        if (HIWORD(wp) != BN_CLICKED) return FALSE;
        for (const auto& c : modelControls) if (c.modelOnly && c.modelOnly==id) {
            SetDlgItemTextW(dlg,c.button,modelOnly(dlg,c) ? L"Show" : c.add);
            return TRUE;
        }
        state->autoRun = false;
        std::string error;
        if (id == IDC_MOVE_SOUND) {
            state->sound = IsDlgButtonChecked(dlg,id)==BST_CHECKED;
            if (!state->sound) {
                snd::clear_cues();
                state->samples.clear();
            }
        } else if (id == IDC_MOVE_RESET) view::reset_movement();
        else if (id == IDC_EMOTES || id == IDC_MOVE_IDLE ||
                 (id >= IDC_MOVE_EMOTE_FIRST && id < IDC_MOVE_EMOTE_FIRST+4)) {
            int clip = -1;
            if (id == IDC_EMOTES) {
                if (auto choice = selectedChoice(dlg,IDC_MOVE_EMOTE_LIST)) clip = int(choice->id);
            }
            else if (id != IDC_MOVE_IDLE) clip = state->quick[id-IDC_MOVE_EMOTE_FIRST];
            const auto kind = view::skill_kind(clip);
            if (kind != view::SkillKind::None) {
                if (view::movement_skill(clip)) {
                    movementSound(*state,kind == view::SkillKind::Water ? view::MovementCue::Stroke :
                                          kind == view::SkillKind::Cast ? view::MovementCue::Dash :
                                          view::MovementCue::Strike);
                } else error = kind == view::SkillKind::Water ? "Swim without a mount to use this skill." :
                                                               "Stand on land without a mount to use this skill.";
            } else if ((clip >= 0 || id == IDC_MOVE_IDLE) && !view::movement_emote(clip))
                error = "Return to land to use an emote.";
        } else {
            auto c = std::find_if(std::begin(modelControls),std::end(modelControls),
                                  [&](const auto& entry) { return entry.button == id; });
            if (c == std::end(modelControls)) return FALSE;
            uint32_t file = 0;
            uint32_t defaultSkin = 0;
            auto type = activeType(*c,*state);
            if (!view::companion_file(type)) {
                if (modelOnly(dlg,*c)) type = view::Companion::Prop;
                if (auto choice = selectedChoice(dlg,c->combo)) {
                    file = choice->file;
                    defaultSkin = choice->defaultSkin;
                    if (choice->prop) type = view::Companion::Prop;
                    if (!file) error = "This collectible has no standalone preview model in the archive.";
                } else {
                    wchar_t text[257]{};
                    GetDlgItemTextW(dlg,c->combo,text,int(std::size(text)));
                    const auto lookup = characterLookup(text);
                    if (!lookup.skinLink) file = lookup.id;
                    if (!file) error = "Select a match or type a model file ID in the list.";
                }
            }
            if (error.empty()) {
                auto cursor = SetCursor(LoadCursorW(nullptr,IDC_WAIT));
                if (view::set_companion(g_app->data_gw2,type,file,error,defaultSkin) && type==view::Companion::Prop)
                    state->propSource = file ? c->combo : 0;
                SetCursor(cursor);
            }
        }
        SetDlgItemTextW(dlg,IDC_MOVE_MESSAGE,core::from_ascii(error).c_str());
        movementLabels(dlg,*state);
        state->lastTick = 0;
        SetFocus(state->surface);
        return TRUE;
    }
    case WM_CLOSE: EndDialog(dlg,0); return TRUE;
    case WM_DESTROY: {
        state->cancel = true;
        snd::clear_cues();
        KillTimer(dlg,1);
        auto surface = state->surface;
        if (GetParent(surface) == dlg) {
            RemoveWindowSubclass(surface,movementKeys,1);
            ShowWindow(surface,SW_HIDE);
            SetParent(surface,state->parent);
            const auto& r = state->previous;
            MoveWindow(surface,r.left,r.top,r.right-r.left,r.bottom-r.top,FALSE);
            ShowWindow(surface,SW_SHOW);
        }
        return TRUE;
    }
    }
    return FALSE;
}

void exploreCharacter(HWND owner, Editor& editorState) {
    std::string error;
    if (!view::begin_movement(g_app->data_gw2,error)) {
        MessageBoxW(owner,core::from_ascii(error).c_str(),L"Explore",MB_ICONWARNING);
        return;
    }
    MovementDialog state;
    state.cache = &editorState.explorer;
    state.surface = g_app->hwnd_model_bgfx;
    state.parent = GetParent(state.surface);
    GetWindowRect(state.surface,&state.previous);
    MapWindowPoints(nullptr,state.parent,reinterpret_cast<POINT*>(&state.previous),2);
    // Keep the archive selection stable for the lifetime of the borrowed window.
    HWND main = g_app->hwnd_main;
    HWND hero = g_app->hero_panel;
    const bool disableMain = IsWindowEnabled(main);
    const bool disableHero = hero && hero != owner && IsWindowEnabled(hero);
    if (disableMain) EnableWindow(main,FALSE);
    if (disableHero) EnableWindow(hero,FALSE);
    auto result = DialogBoxParamW(g_hinstance,MAKEINTRESOURCEW(IDD_MOVEMENT),owner,movementProc,
                                  reinterpret_cast<LPARAM>(&state));
    view::end_movement();
    if (disableHero) EnableWindow(hero,TRUE);
    if (disableMain) EnableWindow(main,TRUE);
    SetForegroundWindow(owner);
    view::refresh_paper_doll_surface();
    if (result == -1) MessageBoxW(owner,L"Could not open the movement preview.",L"Explore",MB_ICONERROR);
}
