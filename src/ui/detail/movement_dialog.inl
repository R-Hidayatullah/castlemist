// The modal host borrows the actual paper doll surface. Its editor, rig,
// equipment and camera stay alive while the movement preview is open.
struct MovementDialog {
    HWND surface = nullptr, parent = nullptr;
    RECT previous{};
    SIZE minimum{};
    int left = 0, clip = -2;
    ULONGLONG lastTick = 0;
    int quick[4] = {-1,-1,-1,-1};
};

struct ModelControl {
    view::Companion type;
    int combo, button;
    const wchar_t* add;
    const wchar_t* remove;
};
constexpr ModelControl modelControls[] = {
    {view::Companion::Mount,IDC_MOVE_MOUNT,IDC_MOVE_RIDE,L"Ride",L"Dismount"},
    {view::Companion::Mini,IDC_MOVE_MINI,IDC_MOVE_FOLLOW,L"Add",L"Remove"},
    {view::Companion::Chair,IDC_MOVE_CHAIR,IDC_MOVE_SIT,L"Use",L"Stand"}
};

void movementLabels(HWND dlg, MovementDialog& state) {
    if (state.clip != view::current_animation()) {
        state.clip = view::current_animation();
        auto label = L"Clip   " + core::from_ascii(view::animation_name(state.clip));
        SetDlgItemTextW(dlg,IDC_MOVE_CLIP,label.c_str());
    }
    for (auto& c : modelControls) {
        const bool active = view::companion_file(c.type) != 0;
        if (bool(IsWindowEnabled(GetDlgItem(dlg,c.combo))) == active) {
            EnableWindow(GetDlgItem(dlg,c.combo),!active);
            SetDlgItemTextW(dlg,c.button,active ? c.remove : c.add);
        }
    }
}

LRESULT CALLBACK movementKeys(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR, DWORD_PTR) {
    if (msg == WM_GETDLGCODE && wp == VK_SPACE) return DLGC_WANTMESSAGE;
    if (msg == WM_KEYDOWN && wp >= '1' && wp <= '4') {
        if (!(lp & (1<<30))) SendMessageW(GetParent(hwnd),WM_COMMAND,IDC_MOVE_EMOTE_FIRST+wp-'1',0);
        return 0;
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
        auto add = [&](int id, const wchar_t* name, uint32_t file) {
            auto label = std::wstring(name)+L"  "+std::to_wstring(file);
            auto row = SendDlgItemMessageW(dlg,id,CB_ADDSTRING,0,reinterpret_cast<LPARAM>(label.c_str()));
            SendDlgItemMessageW(dlg,id,CB_SETITEMDATA,row,file);
        };
        add(IDC_MOVE_MOUNT,L"Raptor",1749836);
        add(IDC_MOVE_MOUNT,L"Springer",1750673);
        add(IDC_MOVE_MOUNT,L"Spooky Springer",1862505);
        add(IDC_MOVE_MINI,L"Rabbit",26096);
        add(IDC_MOVE_MINI,L"Cat",2418392);
        add(IDC_MOVE_CHAIR,L"Stool",70005);
        add(IDC_MOVE_CHAIR,L"Bench",57789);
        for (auto& c : modelControls) {
            SendDlgItemMessageW(dlg,c.combo,CB_SETCURSEL,0,0);
            SendDlgItemMessageW(dlg,c.combo,CB_SETDROPPEDWIDTH,215,0);
            SendDlgItemMessageW(dlg,c.combo,CB_LIMITTEXT,32,0);
        }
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
        SetWindowSubclass(surface,movementKeys,1,0);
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
        const auto now = GetTickCount64();
        const float dt = state->lastTick ? std::min(.1f,float(now-state->lastTick)*.001f) : 0.f;
        state->lastTick = now;
        if (GetForegroundWindow() != dlg || IsIconic(dlg)) return TRUE;
        view::MovementInput input;
        if (GetFocus() == state->surface) {
            auto held = [](int key) { return (GetAsyncKeyState(key)&0x8000) != 0; };
            input.forward = float(held('W'))-float(held('S'));
            input.right = float(held('D'))-float(held('A'));
            input.walk = held(VK_SHIFT);
            input.sprint = held('E');
            input.jump = held(VK_SPACE);
            input.dive = held(VK_CONTROL);
        }
        view::move_character(input,dt);
        movementLabels(dlg,*state);
        InvalidateRect(state->surface,nullptr,FALSE);
        return TRUE;
    }
    case WM_COMMAND: {
        const int id = LOWORD(wp);
        if (id == IDCANCEL) { EndDialog(dlg,0); return TRUE; }
        if (HIWORD(wp) != BN_CLICKED) return FALSE;
        std::string error;
        if (id == IDC_MOVE_RESET) view::reset_movement();
        else if (id == IDC_EMOTES || id == IDC_MOVE_IDLE ||
                 (id >= IDC_MOVE_EMOTE_FIRST && id < IDC_MOVE_EMOTE_FIRST+4)) {
            int clip = -1;
            if (id == IDC_EMOTES) clip = choose_emote(GetDlgItem(dlg,id),true);
            else if (id != IDC_MOVE_IDLE) clip = state->quick[id-IDC_MOVE_EMOTE_FIRST];
            if ((clip >= 0 || id == IDC_MOVE_IDLE) && !view::movement_emote(clip))
                error = "Return to land to use an emote.";
        } else {
            auto c = std::find_if(std::begin(modelControls),std::end(modelControls),
                                  [&](const auto& entry) { return entry.button == id; });
            if (c == std::end(modelControls)) return FALSE;
            uint32_t file = 0;
            if (!view::companion_file(c->type)) {
                auto row = SendDlgItemMessageW(dlg,c->combo,CB_GETCURSEL,0,0);
                if (row != CB_ERR) file = uint32_t(SendDlgItemMessageW(dlg,c->combo,CB_GETITEMDATA,row,0));
                else {
                    wchar_t text[33]{};
                    GetDlgItemTextW(dlg,c->combo,text,int(std::size(text)));
                    wchar_t* end = nullptr;
                    auto value = std::wcstoull(text,&end,10);
                    if (!value || value > UINT32_MAX || *end)
                        error = "Select a preset or type a model file ID.";
                    else file = uint32_t(value);
                }
            }
            if (error.empty()) {
                auto cursor = SetCursor(LoadCursorW(nullptr,IDC_WAIT));
                view::set_companion(g_app->data_gw2,c->type,file,error);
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

void exploreCharacter(HWND owner) {
    std::string error;
    if (!view::begin_movement(error)) {
        MessageBoxW(owner,core::from_ascii(error).c_str(),L"Explore",MB_ICONWARNING);
        return;
    }
    MovementDialog state;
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
