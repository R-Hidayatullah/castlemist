// Shared by Hero and Editor tools. All changes go through the same
// per-slot loader as manual edits, so a rejected model keeps the old piece.
constexpr const wchar_t* randomLabels[] = {L"Equipment", L"Weapons", L"Character"};

void randomizeCharacter(HWND dlg, int action) {
    const int race = view::character_race();
    if (race < 0) return;
    if (action == IDC_RANDOMIZE) {
        HMENU menu = CreatePopupMenu();
        if (!menu) return;
        for (size_t i=0; i<std::size(randomLabels); ++i)
            AppendMenuW(menu,MF_STRING,IDC_RANDOM_EQUIPMENT+i,randomLabels[i]);
        RECT r{};
        GetWindowRect(GetDlgItem(dlg,IDC_RANDOMIZE),&r);
        action = TrackPopupMenu(menu,TPM_RETURNCMD|TPM_NONOTIFY,r.left,r.bottom,0,dlg,nullptr);
        DestroyMenu(menu);
        if (!action) return;
    }

    auto& state = editor(dlg);
    auto& dat = g_app->data_gw2;
    static std::mt19937 rng{std::random_device{}()};
    const auto cursor = SetCursor(LoadCursorW(nullptr,IDC_WAIT));
    using Pool = std::vector<const WardrobeChoice*>;
    Pool primary, secondary;
    std::array<Pool,size_t(Slot::Count)> choices;
    std::unordered_set<uint32_t> twoHanded;
    // Even without an imported API index, these archive models have known
    // grips. Use them only when there are no typed choices for that hand.
    const WardrobeChoice defaults[] = {
        {Slot::MainHand,2596928,0,0,0,0,L"Aurene's Fang"},
        {Slot::MainHand,2212721,0,0,0,0,L"Royal Flame Sword"},
        {Slot::MainHand,2694023,0,0,0,0,L"Seven-Branched Sword"},
        {Slot::Shield,1484967,0,0,0,0,L"Amethyst Shield"},
        {Slot::Shield,1601555,0,0,0,0,L"Shooshadoo"}
    };
    if (action == IDC_RANDOM_WEAPONS) {
        std::unordered_map<uint32_t,std::string_view> kinds;
        for (const auto& model : g_app->api.equipment)
            if (model.kind.starts_with("Weapon/")) kinds.emplace(model.file,model.kind);
        for (const auto& row : state.wardrobe) {
            auto it = kinds.find(row.file);
            if (it == kinds.end()) continue;
            auto kind = it->second.substr(7);
            const bool both = kind=="Axe" || kind=="Dagger" || kind=="Mace" ||
                              kind=="Pistol" || kind=="Sword";
            const bool large = kind=="Greatsword" || kind=="Hammer" || kind=="Rifle" ||
                               kind=="Staff" || kind=="Spear" || kind=="LongBow" ||
                               kind=="Longbow" || kind=="ShortBow" || kind=="Shortbow";
            if (row.slot == Slot::MainHand && (both || large || kind=="Scepter")) {
                primary.push_back(&row);
                if (large) twoHanded.insert(row.file);
            } else if ((row.slot == Slot::Shield && kind=="Shield") ||
                       (row.slot == Slot::OffHand && (both || kind=="Focus" ||
                        kind=="Torch" || kind=="Warhorn"))) secondary.push_back(&row);
        }
        if (primary.empty()) for (auto& row : defaults)
            if (row.slot == Slot::MainHand) primary.push_back(&row);
        if (secondary.empty()) for (auto& row : defaults)
            if (row.slot == Slot::Shield) secondary.push_back(&row);
    } else {
        // Only fitted components from this rig can replace armor or appearance.
        auto catalog = extract::composite::catalog(dat);
        std::unordered_set<uint32_t> fitted, backs;
        for (const auto& model : g_app->api.equipment)
            if (model.kind == "Back") backs.insert(model.file);
        for (const auto& piece : catalog->races[race].files)
            if (piece.model) fitted.insert(piece.model);
        for (const auto& row : state.wardrobe)
            if (row.slot == Slot::Back ? backs.contains(row.file) : fitted.contains(row.file))
                choices[size_t(row.slot)].push_back(&row);
    }

    int changed = 0;
    auto roll = [&](Pool& pool) -> const WardrobeChoice* {
        std::unordered_set<uint32_t> seen;
        std::erase_if(pool,[&](const auto* row) {
            return !row->file || row->file == state.worn[size_t(row->slot)].file ||
                   !seen.insert(row->file).second;
        });
        std::shuffle(pool.begin(),pool.end(),rng);
        std::string error;
        // A large archive may contain thousands of unavailable variants.
        for (size_t i=0; i<std::min<size_t>(pool.size(),12); ++i) {
            const auto& row = *pool[i];
            view::Equipment item;
            item.fileId = row.file;
            item.skinId = row.skin;
            if (!view::equip(dat,row.slot,item,error)) continue;
            state.worn[size_t(row.slot)] = row;
            ++changed;
            return &row;
        }
        return nullptr;
    };

    std::wstring report;
    if (action == IDC_RANDOM_WEAPONS) {
        if (auto main = roll(primary)) {
            report = main->name;
            if (twoHanded.contains(main->file)) {
                view::unequip(Slot::OffHand);
                view::unequip(Slot::Shield);
            } else if (auto second = roll(secondary)) {
                view::unequip(second->slot == Slot::Shield ? Slot::OffHand : Slot::Shield);
                report += L" + " + second->name;
            }
        }
    } else if (action == IDC_RANDOM_EQUIPMENT) {
        if (view::equipped(Slot::Outfit).fileId) {
            roll(choices[size_t(Slot::Outfit)]);
        } else {
            for (Slot slot : {Slot::Chest,Slot::Shoulders,Slot::Gloves,Slot::Legs,Slot::Boots})
                roll(choices[size_t(slot)]);
        }
        roll(choices[size_t(Slot::Head)]);
        roll(choices[size_t(Slot::Back)]);
        if (changed) report = L"Changed " + std::to_wstring(changed) + L" equipment pieces.";
    } else {
        for (Slot slot : {Slot::Face,Slot::Ears,Slot::Hair}) roll(choices[size_t(slot)]);
        view::reset_face();
        auto controls = view::face_controls();
        std::shuffle(controls.begin(),controls.end(),rng);
        for (size_t i=0; i<std::min<size_t>(controls.size(),4); ++i)
            view::set_face_control(controls[i].token,controls[i].bone,
                                   std::uniform_real_distribution<float>(-.35f,.35f)(rng));
        auto tone = std::uniform_int_distribution<size_t>(0,std::size(tones)-1)(rng);
        if (tones[tone] == view::skin_color()) tone = (tone+1)%std::size(tones);
        view::set_skin_color(tones[tone]);
        report = L"Randomized appearance for the current race and gender.";
    }
    if (report.empty()) report = L"No other compatible models were available.";
    auto selected = selectedSlot(dlg);
    if (action == IDC_RANDOM_WEAPONS && (selected == Slot::Shield || selected == Slot::OffHand))
        selected = view::equipped(Slot::Shield).fileId ? Slot::Shield : Slot::OffHand;
    populateSlots(dlg,selected);
    selectSlot(dlg,false);
    if (source(dlg)==wardrobeSource) showWardrobe(dlg);
    status(dlg,report);
    refresh();
    SetCursor(cursor);
}
