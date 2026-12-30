// Included in character_dialog.cpp after the editor's command handlers.
// All equipment operations still go through apply/selectSlot/resolvePreview.
constexpr hs::Rect closeBox{1070,12,36,34}, optionsBox{932,12,130,34};
constexpr hs::Rect exploreBox{790,12,132,34};
constexpr hs::Rect randomBoxes[] = {{433,12,114,34},{554,12,109,34},{670,12,110,34}};
constexpr hs::Rect filterBox{70,82,302,31}, findBox{309,121,63,31};
constexpr hs::Rect prevBox{70,720,68,28}, nextBox{304,720,68,28};
constexpr hs::Rect applyBox{907,494,197,34}, removeBox{907,534,197,34};
constexpr hs::Rect artBox{907,574,197,28};
constexpr hs::Rect resetBox{690,82,196,29};
constexpr hs::Rect navEquipment{12,82,46,50}, navDyes{12,138,46,50}, navOptions{12,194,46,50};

Slot heroTileSlot(const Editor& s, unsigned i) {
    if(i==unsigned(Slot::OffHand) &&
       (s.selected==Slot::Shield || (s.worn[unsigned(Slot::Shield)].file && !s.worn[i].file)))
        return Slot::Shield;
    return Slot(i);
}
const wchar_t* heroTileLabel(unsigned i) {
    return i==unsigned(Slot::OffHand)?L"Off hand":slots[i];
}

const hs::Texture& heroTexture(HWND dlg, uint32_t file, bool chrome = true) {
    static const hs::Texture empty;
    if (!file) return empty;
    auto& s=editor(dlg);
    auto& cache=chrome?s.heroChrome:s.heroIcons;
    if(auto it=cache.find(file);it!=cache.end()) return it->second;
    // Art stays at native resolution; only wardrobe thumbnails are downscaled.
    // Bounded by the recovered manifest and visible rows, respectively.
    auto& order=chrome?s.heroChromeOrder:s.heroIconOrder;
    // Evict one old entry rather than flushing all decoded visible icons.
    if(cache.size() >= (chrome?80u:384u) && !order.empty()) {
        cache.erase(order.front()); order.pop_front();
    }
    order.push_back(file);
    return cache.emplace(file,hs::load(g_app->data_gw2,file,chrome?2048:128)).first->second;
}

void rebuildHeroBackground(HWND dlg) {
    auto& s=editor(dlg);
    s.heroBackground=std::make_unique<hs::Surface>(hs::width,hs::height,0x171a19);
    auto& b=*s.heroBackground;
    // A deliberately restrained fallback when no art decodes. The actual
    // archive image is drawn over it, not replaced with generated artwork.
    for(int y=0;y<hs::height;++y) {
        unsigned v=unsigned(25+15*(hs::height-y)/hs::height);
        b.fill({0,y,hs::width,1},((v+7)<<16)|((v+2)<<8)|v);
    }
    b.fill({62,64,322,690},0x392f23);
    b.fill({384,64,724,690},0x222320);
    const auto& art=heroTexture(dlg,s.heroPage);
    const bool decoded=art.ready();
    if(art.ready()) {
        // The recovered 784279 reference has a 685x682 anchor inside a
        // 1024x1024 authored image. Map that reference to the page area.
        // For alternate art, preserve the whole image instead of assuming
        // the same atlas coordinates.
        if(s.heroPage==hs::pageArt) {
            const hs::Rect src{0,341*art.h/1024,685*art.w/1024,682*art.h/1024};
            b.blit(art,{384,64,724,690},src);
        } else b.blit(art,{384,64,724,690});
    }
    b.fill({0,0,hs::width,58},0x171a18);
    b.fill({0,58,hs::width,2},0x74654c);
    b.fill({8,64,50,690},0x131614);
    b.fill({0,756,hs::width,44},0x181b19);
    b.frame({1,1,hs::width-2,hs::height-2},0x8b8065);
    b.frame({62,64,322,690},0x77654c);
    // The same pixels go into the 3D surface, so the paper doll has the
    // panel artwork behind it instead of the old slate-grey viewport.
    auto rgba=b.cropRgba(hs::viewport);
    s.heroBackgroundOk=view::set_paper_doll_background(hs::viewport.w,hs::viewport.h,rgba) && decoded;
    refresh();
    invalidateHero(dlg);
}

RECT scaledHeroRect(HWND hwnd,hs::Rect r) {
    RECT client{}; GetClientRect(hwnd,&client);
    return {MulDiv(r.x,client.right,hs::width),MulDiv(r.y,client.bottom,hs::height),
            MulDiv(r.x+r.w,client.right,hs::width),MulDiv(r.y+r.h,client.bottom,hs::height)};
}
POINT heroPoint(HWND hwnd,int x,int y) {
    RECT r{}; GetClientRect(hwnd,&r);
    return {MulDiv(x,hs::width,std::max(1L,r.right)),MulDiv(y,hs::height,std::max(1L,r.bottom))};
}
void invalidateHeroRegion(HWND hwnd, hs::Rect r) {
    if(r.w<=0 || r.h<=0) return;
    auto dst=scaledHeroRect(hwnd,r);
    InvalidateRect(hwnd,&dst,FALSE);
}
void invalidateHeroInventory(HWND hwnd) {
    invalidateHeroRegion(hwnd,{62,159,322,594});
    invalidateHeroRegion(hwnd,{0,756,hs::width,44});
}
hs::Rect heroHoverRect(const Editor& s,int x,int y) {
    for (auto r : randomBoxes) if (r.contains(x,y)) return r;
    if(hs::indexAt(x,y,s.heroScroll,s.visible.size())>=0) {
        const int col=(x-hs::inventory.x)/(hs::cell+hs::gap), row=(y-hs::inventory.y)/(hs::cell+hs::gap);
        return hs::itemRect(row*hs::columns+col);
    }
    for(auto r:hs::slotRects) if(r.contains(x,y)) return {r.x-4,r.y-3,r.w+8,r.h+6};
    for(auto r:{closeBox,optionsBox,exploreBox,filterBox,findBox,prevBox,nextBox,applyBox,removeBox,artBox,resetBox,navEquipment,navDyes,navOptions})
        if(r.contains(x,y)) return r;
    return {0,0,0,0};
}
void updateHeroHover(HWND hwnd,Editor& s,int x,int y) {
    auto a=heroHoverRect(s,s.heroHoverX,s.heroHoverY), b=heroHoverRect(s,x,y);
    s.heroHoverX=x; s.heroHoverY=y;
    if(a.x==b.x && a.y==b.y && a.w==b.w && a.h==b.h) return;
    invalidateHeroRegion(hwnd,a); invalidateHeroRegion(hwnd,b);
    invalidateHeroRegion(hwnd,{0,756,hs::width,44});
}
void scrollHero(HWND hwnd, Editor& s, int delta) {
    const int next=std::clamp(s.heroScroll+delta,0,hs::maxScroll(s.visible.size()));
    if(next!=s.heroScroll) { s.heroScroll=next; invalidateHeroInventory(hwnd); }
}
void heroText(HWND hwnd,HDC dc,hs::Rect r,const std::wstring& text,COLORREF color=RGB(223,211,183),UINT format=DT_SINGLELINE|DT_VCENTER|DT_END_ELLIPSIS|DT_NOPREFIX) {
    auto dst=scaledHeroRect(hwnd,r);
    SetTextColor(dc,color); DrawTextW(dc,text.c_str(),-1,&dst,format);
}
void drawHeroPanel(HWND hwnd,HWND dlg,HDC dc) {
    auto& s=editor(dlg);
    if(!s.heroBackground) rebuildHeroBackground(dlg);
    hs::Surface canvas=*s.heroBackground;
    auto hover=[&](hs::Rect r){ return r.contains(s.heroHoverX,s.heroHoverY); };
    auto button=[&](hs::Rect r,bool selected=false) {
        canvas.fill(r,selected?0x68573d:hover(r)?0x504738:0x302f29);
        canvas.frame(r,selected?0xcab382:hover(r)?0xc3ae7e:0x827457);
    };
    button(closeBox); button(optionsBox); button(filterBox); button(findBox);
    if(view::character_race()>=0) {
        button(exploreBox);
        for (auto r : randomBoxes) button(r);
    }
    button(prevBox); button(nextBox); button(applyBox); button(removeBox); button(artBox); button(resetBox);
    button(navEquipment,true); button(navDyes); button(navOptions);
    // The former candidate IDs visibly depict arrows/refresh, not Hero
    // navigation categories. Use honest labels until the actual art is mapped.
    // Draw actual slot art at the recovered 128/54 anchor ratio. Restrict
    // decorative overhang to the slot column to keep input/viewport clean.
    for(unsigned i=0;i<unsigned(Slot::Count);++i) {
        const auto r=hs::slotRects[i];
        if(r.w<=0) continue;
        const auto slot=heroTileSlot(s,i);
        canvas.fill(r,0x1d201e);
        const auto& t=heroTexture(dlg,s.slotArt[unsigned(slot)]);
        if(t.ready()) {
            // Map the complete authored image through the native anchor,
            // with a scissor to prevent overlap into another slot's hit area.
            canvas.blit(t,hs::artworkRect(r),{0,0,t.w,t.h},255,{r.x-4,r.y-3,r.w+8,r.h+6});
        }
        const auto& worn=s.worn[unsigned(slot)];
        if(worn.icon) canvas.blit(heroTexture(dlg,worn.icon,false),{r.x+3,r.y+3,r.w-6,r.h-6});
        canvas.frame(r,hs::sameEquipmentSlot(unsigned(s.selected),i)?0xf0d6a0:hover(r)?0xd6c094:0x77705e);
    }
    // Inventory is virtualized: only visible cells decode images. A failed
    // decode is cached and rendered as a file-ID label, not a black texture.
    s.heroScroll=std::clamp(s.heroScroll,0,hs::maxScroll(s.visible.size()));
    const int selected=int(SendDlgItemMessageW(dlg,IDC_VARIANT,LB_GETCURSEL,0,0));
    // The model remains visible while Editor tools are open. Do not present
    // its appearance catalog as if those rows belong to Hero Equipment.
    for(int n=0;s.heroEquipmentBrowse && n<hs::columns*hs::rows;++n) {
        size_t i=size_t(s.heroScroll)*hs::columns+n;
        if(i>=s.visible.size()) break;
        auto r=hs::itemRect(n); button(r,int(i)==selected);
        canvas.blit(heroTexture(dlg,s.visible[i]->icon,false),{r.x+2,r.y+2,r.w-4,r.h-4});
        canvas.frame(r,int(i)==selected?0xf0d6a0:hover(r)?0xd6c094:0x796e58);
    }
    const int maxScroll=hs::maxScroll(s.visible.size());
    canvas.fill({376,166,5,528},0x151613);
    if(s.heroEquipmentBrowse && maxScroll) {
        int thumb=std::max(20,528*hs::rows/(maxScroll+hs::rows));
        canvas.fill({376,166+(528-thumb)*s.heroScroll/maxScroll,5,thumb},0xa28f6c);
    }
    RECT rc{}; GetClientRect(hwnd,&rc);
    BITMAPINFO info{}; info.bmiHeader.biSize=sizeof(BITMAPINFOHEADER); info.bmiHeader.biWidth=hs::width;
    info.bmiHeader.biHeight=-hs::height; info.bmiHeader.biPlanes=1; info.bmiHeader.biBitCount=32;
    SetStretchBltMode(dc,HALFTONE); SetBrushOrgEx(dc,0,0,nullptr);
    StretchDIBits(dc,0,0,rc.right,rc.bottom,0,0,hs::width,hs::height,canvas.pixels.data(),&info,DIB_RGB_COLORS,SRCCOPY);
    auto saved=SaveDC(dc); SetBkMode(dc,TRANSPARENT);
    if(s.heroFont) SelectObject(dc,s.heroFont);
    const COLORREF titleColor=RGB(239,222,187), muted=RGB(172,164,145);
    auto label=[&](hs::Rect r,const std::wstring& v,COLORREF c=RGB(223,211,183)){heroText(hwnd,dc,r,v,c);};
    auto center=[&](hs::Rect r,const std::wstring& v){heroText(hwnd,dc,r,v,titleColor,DT_CENTER|DT_VCENTER|DT_SINGLELINE|DT_NOPREFIX);};
    label({20,5,400,46},L"Hero   /   Equipment",titleColor);
    if(view::character_race()>=0) {
        label({339,12,92,34},L"Randomize",muted);
        for (size_t i=0; i<std::size(randomBoxes); ++i) center(randomBoxes[i],randomLabels[i]);
        center(exploreBox,L"Explore");
    } else label({390,12,390,34},L"CastleMist offline preview",muted);
    center(closeBox,L"X"); center(optionsBox,L"Editor tools");
    center(findBox,L"Find"); center(prevBox,L"<"); center(nextBox,L">"); center(applyBox,L"Apply selected"); center(removeBox,L"Remove piece"); center(artBox,L"Slot artwork..."); center(resetBox,L"Reset camera");
    center(navEquipment,L"Equip"); center(navDyes,L"Dyes"); center(navOptions,L"Tools");
    wchar_t sourceLabel[128]{}; GetDlgItemTextW(dlg,IDC_SOURCE,sourceLabel,128);
    const bool all=IsDlgButtonChecked(dlg,IDC_ALL_SLOTS)==BST_CHECKED;
    label({78,82,286,31},std::wstring(sourceLabel)+(all?L" / All slots":L" / Selected slot")+L"  v");
    if(s.heroEquipmentBrowse) {
        label({145,720,155,28},std::to_wstring(s.visible.size())+L" results",muted);
        label({395,82,285,29},L"Equipment / "+std::wstring(slots[int(s.selected)]),titleColor);
    } else {
        label({76,180,290,26},L"Editor tools active",titleColor);
        heroText(hwnd,dc,{76,214,290,90},L"Return to the Hero window to browse equipment.",muted,DT_WORDBREAK|DT_NOPREFIX);
        label({395,82,285,29},L"Equipment preview",titleColor);
    }
    for(unsigned i=0;i<unsigned(Slot::Count);++i) {
        auto r=hs::slotRects[i]; if(r.w<=0) continue;
        const auto slot=unsigned(heroTileSlot(s,i));
        if(!heroTexture(dlg,s.slotArt[slot]).ready() && !heroTexture(dlg,s.worn[slot].icon,false).ready())
            heroText(hwnd,dc,{r.x+2,r.y+2,r.w-4,r.h-4},heroTileLabel(i),muted,DT_CENTER|DT_WORDBREAK|DT_NOPREFIX);
        if(i==unsigned(Slot::Back)) label({r.x+r.w+6,r.y,123,r.h},slots[i],muted);
    }
    for(int n=0;s.heroEquipmentBrowse && n<hs::columns*hs::rows;++n) {
        size_t i=size_t(s.heroScroll)*hs::columns+n;
        if(i>=s.visible.size()) break;
        const auto& row=*s.visible[i];
        if(!heroTexture(dlg,row.icon,false).ready()) {
            auto r=hs::itemRect(n); heroText(hwnd,dc,{r.x+3,r.y+2,r.w-6,r.h-4},row.name,titleColor,DT_CENTER|DT_WORDBREAK|DT_NOPREFIX|DT_END_ELLIPSIS);
        }
    }
    auto& worn=s.worn[int(s.selected)];
    label({907,444,197,20},slots[int(s.selected)],titleColor);
    label({907,465,197,23},worn.file?worn.name:L"Empty",muted);
    label({907,680,197,20},L"Page art: "+std::to_wstring(s.heroPage)+L"  v",muted);
    label({907,700,197,20},s.heroBackgroundOk?L"Paper doll: textured":L"Paper doll: fallback",muted);
    wchar_t message[512]{}; GetDlgItemTextW(dlg,IDC_CHARACTER_STATUS,message,512);
    std::wstring footer=message;
    int hovered=hs::indexAt(s.heroHoverX,s.heroHoverY,s.heroScroll,s.visible.size());
    if(s.heroEquipmentBrowse && hovered>=0) {
        auto& row=*s.visible[size_t(hovered)]; footer=row.name+L"   |   File "+std::to_wstring(row.file)+L"   |   "+slots[int(row.slot)];
    }
    for(unsigned i=0;i<unsigned(Slot::Count);++i) if(hover(hs::slotRects[i])) {
        const auto slot=unsigned(heroTileSlot(s,i));
        auto& a=heroTexture(dlg,s.slotArt[slot]);
        footer=std::wstring(slots[slot])+L"   |   "+(s.worn[slot].file?s.worn[slot].name:L"Empty")+L"   |   Art file "+std::to_wstring(s.slotArt[slot])+L" / Base "+std::to_wstring(a.baseId)+(a.ready()?L" (decoded)":L" (fallback)"); break;
    }
    label({14,758,1092,39},footer,muted);
    RestoreDC(dc,saved);
}

// Compose artwork AND GDI labels offscreen. The target DC clips child HWNDs,
// so scrolling the inventory never paints over the bgfx swapchain.
void paintHeroPanel(HWND hwnd,HWND dlg,HDC target,const RECT& dirty) {
    RECT rc{}; GetClientRect(hwnd,&rc);
    if(rc.right<=0 || rc.bottom<=0) return;
    HDC mem=CreateCompatibleDC(target);
    HBITMAP bitmap=mem?CreateCompatibleBitmap(target,rc.right,rc.bottom):nullptr;
    HGDIOBJ old=bitmap?SelectObject(mem,bitmap):nullptr;
    if(old && old!=HGDI_ERROR) {
        drawHeroPanel(hwnd,dlg,mem);
        BitBlt(target,dirty.left,dirty.top,dirty.right-dirty.left,dirty.bottom-dirty.top,
               mem,dirty.left,dirty.top,SRCCOPY);
        SelectObject(mem,old);
    } else drawHeroPanel(hwnd,dlg,target);
    if(bitmap) DeleteObject(bitmap);
    if(mem) DeleteDC(mem);
}

void heroCommand(HWND dlg,int id) { SendMessageW(dlg,WM_COMMAND,MAKEWPARAM(id,BN_CLICKED),0); }
void heroSelect(HWND dlg,Slot slot) {
    auto& s=editor(dlg); s.selected=slot; repaintHeroSlots(dlg); selectSlot(dlg); invalidateHero(dlg,true);
}
void heroArtMenu(HWND hwnd,HWND dlg,POINT screen,bool slotArt) {
    auto& s=editor(dlg);
    HMENU menu=CreatePopupMenu();
    AppendMenuW(menu,MF_STRING,1,L"None / fallback");
    std::vector<uint32_t> files;
    if(slotArt) files.assign(std::begin(hero_art::candidates),std::end(hero_art::candidates));
    else files={784279,156327,2208340,605026,784268,784278,784280,784284,784283,784282,784281,784285,784286,784308,2208335,2229701,2229702};
    for(size_t i=0;i<files.size();++i) {
        const auto base=get_by_base_id(g_app->data_gw2,files[i]);
        auto label=L"File "+std::to_wstring(files[i])+L" / Base "+std::to_wstring(base);
        uint32_t active=slotArt?s.slotArt[int(s.selected)]:s.heroPage;
        AppendMenuW(menu,MF_STRING|(active==files[i]?MF_CHECKED:0),UINT_PTR(i+2),label.c_str());
    }
    if(slotArt) { AppendMenuW(menu,MF_SEPARATOR,0,nullptr); AppendMenuW(menu,MF_STRING,1000,L"Remove equipped piece"); }
    auto id=TrackPopupMenu(menu,TPM_RETURNCMD|TPM_NONOTIFY|TPM_RIGHTBUTTON,screen.x,screen.y,0,hwnd,nullptr);
    DestroyMenu(menu);
    if(id==1000) { heroCommand(dlg,IDC_UNEQUIP); return; }
    if(id<=0 || size_t(id)>files.size()+1) return;
    uint32_t file=id==1?0:files[id-2];
    if(slotArt) { s.slotArt[int(s.selected)]=file; syncHeroArt(dlg); repaintHeroSlots(dlg); }
    else { s.heroPage=file; rebuildHeroBackground(dlg); }
    auto& t=heroTexture(dlg,file);
    status(dlg,L"Art file "+std::to_wstring(file)+L" / Base "+std::to_wstring(t.baseId)+(t.ready()?L" decoded":L" fallback"));
}
void heroFilterMenu(HWND hwnd,HWND dlg,POINT screen) {
    auto menu=CreatePopupMenu();
    const wchar_t* names[]={L"Model file",L"Skin",L"Outfit",L"Item",L"Wardrobe (selected slot)",L"Wardrobe (all slots)"};
    for(unsigned i=0;i<std::size(names);++i) if(i!=2) AppendMenuW(menu,MF_STRING,i+1,names[i]);
    auto id=TrackPopupMenu(menu,TPM_RETURNCMD|TPM_NONOTIFY,screen.x,screen.y,0,hwnd,nullptr); DestroyMenu(menu);
    if(!id) return;
    resetSource(dlg,std::min(int(id)-1,wardrobeSource));
    CheckDlgButton(dlg,IDC_ALL_SLOTS,id==6?BST_CHECKED:BST_UNCHECKED);
    if(id>=5) showWardrobe(dlg);
    invalidateHero(dlg,true);
}
void closeHero(HWND dlg) {
    DestroyWindow(dlg);
    if (g_app) relayout();
}
void heroTools(HWND dlg) {
    auto& s=editor(dlg);
    s.heroEquipmentBrowse=false;
    invalidateHero(dlg);
    if(source(dlg)==wardrobeSource) showWardrobe(dlg);
    ShowWindow(dlg,SW_SHOW); SetForegroundWindow(dlg);
}
void resumeHero(HWND dlg) {
    auto& s=editor(dlg);
    s.heroEquipmentBrowse=true;
    if(!hs::equipmentSlot(unsigned(s.selected)) || source(dlg)==2) heroSelect(dlg,Slot::Chest);
    else if(source(dlg)==wardrobeSource) showWardrobe(dlg);
    invalidateHero(dlg,true);
    ShowWindow(dlg,SW_HIDE); SetForegroundWindow(s.hero);
}
void heroMoveChildren(HWND hwnd,HWND dlg) {
    auto& s=editor(dlg);
    if(s.heroSearch) {
        auto r=scaledHeroRect(hwnd,hs::search);
        MoveWindow(s.heroSearch,r.left,r.top,r.right-r.left,r.bottom-r.top,TRUE);
        RECT client{}; GetClientRect(hwnd,&client);
        HFONT next=CreateFontW(-std::max(10,MulDiv(16,client.bottom,hs::height)),0,0,0,FW_NORMAL,FALSE,FALSE,FALSE,DEFAULT_CHARSET,OUT_DEFAULT_PRECIS,CLIP_DEFAULT_PRECIS,CLEARTYPE_QUALITY,DEFAULT_PITCH|FF_DONTCARE,L"Segoe UI");
        if(next) { SendMessageW(s.heroSearch,WM_SETFONT,reinterpret_cast<WPARAM>(next),TRUE); if(s.heroFont) DeleteObject(s.heroFont); s.heroFont=next; }
    }
    if(g_app && GetParent(g_app->hwnd_model_bgfx)==hwnd) {
        auto r=scaledHeroRect(hwnd,hs::viewport);
        auto model=g_app->hwnd_model_bgfx;
        SetWindowPos(model,nullptr,r.left,r.top,r.right-r.left,r.bottom-r.top,SWP_NOZORDER|SWP_NOACTIVATE);
        RECT actual{}; GetClientRect(model,&actual);
        view::on_resize(actual.right-actual.left,actual.bottom-actual.top);
        InvalidateRect(model,nullptr,FALSE);
    }
}
LRESULT CALLBACK heroSearchProc(HWND hwnd,UINT msg,WPARAM wp,LPARAM lp,UINT_PTR, DWORD_PTR data) {
    auto dlg=reinterpret_cast<HWND>(data);
    if(msg==WM_KEYDOWN && wp==VK_RETURN && IsWindow(dlg)) { heroCommand(dlg,IDC_RESOLVE); return 0; }
    if(msg==WM_CHAR && wp==VK_RETURN) return 0;
    return DefSubclassProc(hwnd,msg,wp,lp);
}
LRESULT CALLBACK heroProc(HWND hwnd,UINT msg,WPARAM wp,LPARAM lp) {
    if(msg==WM_NCCREATE) {
        SetWindowLongPtrW(hwnd,GWLP_USERDATA,reinterpret_cast<LONG_PTR>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams));
    }
    HWND dlg=reinterpret_cast<HWND>(GetWindowLongPtrW(hwnd,GWLP_USERDATA));
    if(!dlg || !IsWindow(dlg) || !GetWindowLongPtrW(dlg,DWLP_USER)) return DefWindowProcW(hwnd,msg,wp,lp);
    auto& s=editor(dlg);
    switch(msg) {
    case WM_CREATE:
        s.hero=hwnd;
        s.heroSearch=CreateWindowExW(0,L"EDIT",L"",WS_CHILD|WS_VISIBLE|WS_TABSTOP|ES_AUTOHSCROLL,0,0,10,10,hwnd,reinterpret_cast<HMENU>(1),g_hinstance,nullptr);
        if(!s.heroSearch) { s.hero=nullptr; return -1; }
        SetWindowSubclass(s.heroSearch,heroSearchProc,1,reinterpret_cast<DWORD_PTR>(dlg));
        SendMessageW(s.heroSearch,EM_SETLIMITTEXT,127,0);
        SendMessageW(s.heroSearch,EM_SETCUEBANNER,FALSE,reinterpret_cast<LPARAM>(L"Search name or ID..."));
        heroMoveChildren(hwnd,dlg); invalidateHero(dlg,true); return 0;
    case WM_SIZE: heroMoveChildren(hwnd,dlg); InvalidateRect(hwnd,nullptr,FALSE); return 0;
    case WM_PAINT: { PAINTSTRUCT ps{}; auto dc=BeginPaint(hwnd,&ps); paintHeroPanel(hwnd,dlg,dc,ps.rcPaint); EndPaint(hwnd,&ps); return 0; }
    case WM_ACTIVATE:
        if(LOWORD(wp)!=WA_INACTIVE && !s.heroEquipmentBrowse && g_app && g_app->hero_panel==hwnd) resumeHero(dlg);
        return 0;
    case WM_ERASEBKGND: return 1;
    case WM_CTLCOLOREDIT: {
        static HBRUSH brush=CreateSolidBrush(RGB(28,27,23));
        SetTextColor(reinterpret_cast<HDC>(wp),RGB(230,220,194)); SetBkColor(reinterpret_cast<HDC>(wp),RGB(28,27,23));
        return reinterpret_cast<LRESULT>(brush);
    }
    case WM_COMMAND:
        if(LOWORD(wp)==1 && HIWORD(wp)==EN_CHANGE && !s.heroSync) {
            wchar_t text[128]{}; GetWindowTextW(s.heroSearch,text,128); SetDlgItemTextW(dlg,IDC_ASSET_ID,text);
            invalidateHero(dlg);
        }
        return 0;
    case WM_NCHITTEST: {
        POINT pt{GET_X_LPARAM(lp),GET_Y_LPARAM(lp)}; ScreenToClient(hwnd,&pt); auto p=heroPoint(hwnd,pt.x,pt.y);
        for (auto r : randomBoxes) if (r.contains(p.x,p.y)) return HTCLIENT;
        if(p.y>=0 && p.y<58 && !closeBox.contains(p.x,p.y)&&!optionsBox.contains(p.x,p.y)
           && !exploreBox.contains(p.x,p.y)) return HTCAPTION;
        return HTCLIENT;
    }
    case WM_MOUSEMOVE: {
        auto p=heroPoint(hwnd,GET_X_LPARAM(lp),GET_Y_LPARAM(lp));
        updateHeroHover(hwnd,s,p.x,p.y);
        TRACKMOUSEEVENT t{sizeof(t),TME_LEAVE,hwnd,0}; TrackMouseEvent(&t); return 0;
    }
    case WM_MOUSELEAVE: updateHeroHover(hwnd,s,-1,-1); return 0;
    case WM_MOUSEWHEEL: {
        if(s.heroPressed>=0) return 0;
        s.heroWheel+=GET_WHEEL_DELTA_WPARAM(wp);
        const int delta=s.heroWheel/WHEEL_DELTA; s.heroWheel%=WHEEL_DELTA;
        scrollHero(hwnd,s,-delta); return 0;
    }
    case WM_LBUTTONDOWN: {
        auto p=heroPoint(hwnd,GET_X_LPARAM(lp),GET_Y_LPARAM(lp)); SetFocus(hwnd);
        s.heroPressed=hs::indexAt(p.x,p.y,s.heroScroll,s.visible.size());
        if(s.heroPressed>=0) { SetCapture(hwnd); return 0; }
        POINT screen{GET_X_LPARAM(lp),GET_Y_LPARAM(lp)}; ClientToScreen(hwnd,&screen);
        auto hit=[&](hs::Rect r){return r.contains(p.x,p.y);};
        if(hit(closeBox)) { closeHero(dlg); return 0; }
        if (view::character_race()>=0) for (size_t i=0; i<std::size(randomBoxes); ++i)
            if (hit(randomBoxes[i])) { heroCommand(dlg,IDC_RANDOM_EQUIPMENT+int(i)); return 0; }
        if(hit(exploreBox) && view::character_race()>=0) { exploreCharacter(hwnd,s); return 0; }
        if(hit(optionsBox)||hit(navDyes)||hit(navOptions)) heroTools(dlg);
        else if(hit(navEquipment)) heroSelect(dlg,Slot::Chest);
        else if(hit(filterBox)) heroFilterMenu(hwnd,dlg,screen);
        else if(hit(findBox)) heroCommand(dlg,IDC_RESOLVE);
        else if(hit(prevBox)||hit(nextBox)) {scrollHero(hwnd,s,hit(prevBox)?-hs::rows:hs::rows); return 0;}
        else if(p.x>=374&&p.x<=383&&p.y>=166&&p.y<694) {scrollHero(hwnd,s,(p.y-166)*hs::maxScroll(s.visible.size())/527-s.heroScroll); return 0;}
        else if(hit(applyBox)) heroCommand(dlg,IDC_EQUIP);
        else if(hit(removeBox)) heroCommand(dlg,IDC_UNEQUIP);
        else if(hit(artBox)) heroArtMenu(hwnd,dlg,screen,true);
        else if(hit(resetBox)) { view::reset_paper_doll_view(); refresh(); }
        else if(p.x>=907&&p.y>=675&&p.y<730) heroArtMenu(hwnd,dlg,screen,false);
        else for(unsigned i=0;i<unsigned(Slot::Count);++i) if(hit(hs::slotRects[i])) {heroSelect(dlg,heroTileSlot(s,i));break;}
        InvalidateRect(hwnd,nullptr,FALSE); return 0;
    }
    case WM_LBUTTONUP: {
        if(s.heroPressed<0) return 0;
        int i=s.heroPressed; s.heroPressed=-1; if(GetCapture()==hwnd) ReleaseCapture();
        if(size_t(i)>=s.visible.size()) return 0;
        auto p=heroPoint(hwnd,GET_X_LPARAM(lp),GET_Y_LPARAM(lp));
        bool valid=hs::indexAt(p.x,p.y,s.heroScroll,s.visible.size())==i;
        for(unsigned j=0;j<unsigned(Slot::Count);++j) if(hs::slotRects[j].contains(p.x,p.y)) {
            valid=hs::sameEquipmentSlot(j,unsigned(s.visible[i]->slot));
            if(!valid) status(dlg,L"This item does not fit that equipment slot. Select the matching slot first.");
            break;
        }
        if(valid) { SendDlgItemMessageW(dlg,IDC_VARIANT,LB_SETCURSEL,i,0); apply(dlg); }
        invalidateHero(dlg); return 0;
    }
    case WM_CAPTURECHANGED: s.heroPressed=-1; return 0;
    case WM_RBUTTONUP: {
        auto p=heroPoint(hwnd,GET_X_LPARAM(lp),GET_Y_LPARAM(lp));
        POINT screen{GET_X_LPARAM(lp),GET_Y_LPARAM(lp)}; ClientToScreen(hwnd,&screen);
        for(unsigned i=0;i<unsigned(Slot::Count);++i) if(hs::slotRects[i].contains(p.x,p.y)) {
            heroSelect(dlg,heroTileSlot(s,i)); heroArtMenu(hwnd,dlg,screen,true); return 0;
        }
        heroArtMenu(hwnd,dlg,screen,false); return 0;
    }
    case WM_KEYDOWN:
        if(wp==VK_ESCAPE) { closeHero(dlg); return 0; }
        if(wp==VK_RETURN) heroCommand(dlg,IDC_EQUIP);
        if(wp==VK_DELETE) heroCommand(dlg,IDC_UNEQUIP);
        if(wp=='F' && (GetKeyState(VK_CONTROL)&0x8000)) SetFocus(s.heroSearch);
        if(wp==VK_UP||wp==VK_DOWN) scrollHero(hwnd,s,wp==VK_UP?-1:1);
        return 0;
    case WM_CLOSE: closeHero(dlg); return 0;
    case WM_DESTROY:
        // Restore the actual bgfx target before Windows destroys its children.
        // It retains its device, model, animations, rig and equipment.
        if(g_app && GetParent(g_app->hwnd_model_bgfx)==hwnd) {
            ShowWindow(g_app->hwnd_model_bgfx,SW_HIDE);
            auto model=g_app->hwnd_model_bgfx;
            SetParent(model,g_app->hwnd_main);
            SetWindowLongPtrW(model,GWL_EXSTYLE,s.heroModelExStyle);
            SetWindowPos(model,nullptr,0,0,0,0,SWP_NOMOVE|SWP_NOSIZE|SWP_NOZORDER|SWP_NOACTIVATE|SWP_FRAMECHANGED);
            view::clear_paper_doll_background();
            view::reset_view();
            view::refresh_paper_doll_surface();
        }
        if(g_app && g_app->hero_panel==hwnd) g_app->hero_panel=nullptr;
        s.hero=nullptr;
        s.heroEquipmentBrowse=false;
        if(s.heroFont) { if(IsWindow(s.heroSearch)) SendMessageW(s.heroSearch,WM_SETFONT,reinterpret_cast<WPARAM>(GetStockObject(DEFAULT_GUI_FONT)),FALSE); DeleteObject(s.heroFont); s.heroFont=nullptr; }
        s.heroSearch=nullptr;
        return 0;
    }
    return DefWindowProcW(hwnd,msg,wp,lp);
}

void showHero(HWND dlg) {
    WNDCLASSEXW cls{}; cls.cbSize=sizeof(cls); cls.lpfnWndProc=heroProc; cls.hInstance=g_hinstance;
    cls.hCursor=LoadCursorW(nullptr,IDC_ARROW); cls.lpszClassName=L"CastleMistHeroEquipment";
    if(!RegisterClassExW(&cls) && GetLastError()!=ERROR_CLASS_ALREADY_EXISTS) {ShowWindow(dlg,SW_SHOW);return;}
    MONITORINFO mi{}; mi.cbSize=sizeof(mi); GetMonitorInfoW(MonitorFromWindow(g_app->hwnd_main,MONITOR_DEFAULTTONEAREST),&mi);
    int aw=std::max(320L,mi.rcWork.right-mi.rcWork.left-32), ah=std::max(240L,mi.rcWork.bottom-mi.rcWork.top-32);
    int w=std::min(hs::width,std::min(aw,ah*hs::width/hs::height)), h=w*hs::height/hs::width;
    HWND panel=CreateWindowExW(WS_EX_TOOLWINDOW,cls.lpszClassName,L"Hero - Equipment",WS_POPUP|WS_CLIPCHILDREN,
        mi.rcWork.left+(aw+32-w)/2,mi.rcWork.top+(ah+32-h)/2,w,h,g_app->hwnd_main,nullptr,g_hinstance,dlg);
    if(!panel) { ShowWindow(dlg,SW_SHOW); return; }
    auto& s=editor(dlg);
    s.heroEquipmentBrowse=true;
    CheckDlgButton(dlg,IDC_ALL_SLOTS,BST_CHECKED);
    showWardrobe(dlg);
    auto model=g_app->hwnd_model_bgfx;
    s.heroModelExStyle=GetWindowLongPtrW(model,GWL_EXSTYLE);
    ShowWindow(model,SW_HIDE);
    if(!SetParent(model,panel)) {
        DestroyWindow(panel); ShowWindow(dlg,SW_SHOW); relayout(); return;
    }
    g_app->hero_panel=panel;
    SetWindowLongPtrW(model,GWL_EXSTYLE,s.heroModelExStyle & ~LONG_PTR(WS_EX_CLIENTEDGE|WS_EX_STATICEDGE));
    SetWindowPos(model,nullptr,0,0,0,0,SWP_NOMOVE|SWP_NOSIZE|SWP_NOZORDER|SWP_NOACTIVATE|SWP_FRAMECHANGED);
    heroMoveChildren(panel,dlg);
    rebuildHeroBackground(dlg);
    view::reset_paper_doll_view();
    ShowWindow(dlg,SW_HIDE); ShowWindow(panel,SW_SHOW); ShowWindow(model,SW_SHOW);
    view::refresh_paper_doll_surface();
    SetForegroundWindow(panel);
    RedrawWindow(model,nullptr,nullptr,RDW_INVALIDATE|RDW_NOERASE|RDW_UPDATENOW);
}
