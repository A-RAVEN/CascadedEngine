auto dragRef = [&](std::string const& key, float y, std::string const& mode = "") {
    auto loc = pageEval("(()=>{let r=document.querySelector('.tree-file[data-path=\"" + key +
        "\"]');for(let p=r.parentElement;p;p=p.parentElement)if(p.tagName==='DETAILS')p.open=true;"
        "r.scrollIntoView({block:'center'});let b=r.getBoundingClientRect();let x=Math.round(b.x+36),y=Math.round(b.y+b.height/2);"
        "return r.contains(document.elementFromPoint(x,y))?'loc='+[x,y,innerWidth,innerHeight].join(','):'hidden';})()");
    int x1, y1, w, h;
    auto offset = loc.find("loc=");
    cacore::Rect<float> rect{};
    if (offset == loc.npos || std::sscanf(loc.c_str()+offset,"loc=%d,%d,%d,%d",&x1,&y1,&w,&h) != 4 ||
        !ctx.pIMGUIContext->GetSceneViewContentRect(1,&rect)) fail("E_REF_ROW", key + loc);
    auto origin = ImGui::GetMainViewport()->Pos;
    auto inspector = panelOrigin("Inspector");
    float x = rect.x + x1 * rect.width/w, start = rect.y + y1 * rect.height/h;
    auto pointer = [&](float px, float py, int action) {
        cawindow::WindowEvent e{action < 0 ? cawindow::InputKind::Move : cawindow::InputKind::Button};
        e.x = px; e.y = py; e.key = 0; e.action = action < 0 ? 0 : action;
        frameHost.syntheticMouse = true; frameHost.mouseX = origin.x + px; frameHost.mouseY = origin.y + py;
        if (action >= 0) frameHost.mouseDown = action == 1;
        sendInput(e); runFrames(3);
    };
    auto value = readText("reference_key"), selected = readText("asset_document"), entity = readText("scene_selection");
    auto changes = readInt("reference_changes"), edited = readInt("asset_dirty"), dirty = readInt("scene_dirty");
    frameHost.mouseDown = false;
    pointer(x,start,-1); pointer(x,start,1); pointer(x+14,start,-1);
    pumpUntil([&] {return readInt("reference_drag") == 1;},6000,"CEF pointer drag confirmed");
    float tx = inspector.x-origin.x+26, ty = inspector.y-origin.y+y;
    pointer(tx,ty,-1);
    CA_LOG("Reference hover {} mode={} hit={} value={} changes={}",key,mode,readInt("reference_hover"),value,changes);
    if (!readInt("reference_hover")) refShot("miss");
    if (!readInt("reference_hover") || value != readText("reference_key") || changes != readInt("reference_changes") ||
        selected != readText("asset_document") || entity != readText("scene_selection") ||
        dirty != readInt("scene_dirty") || edited != readInt("asset_dirty"))
        fail("E_REF_HOVER", key + " / " + readText("reference_key"));
    if (mode == "outside") {
        tx = inspector.x-origin.x + 14;
        ty = inspector.y-origin.y + line/2;
        pointer(tx,ty,-1);
        if (readInt("reference_hover")) fail("E_REF_OUTSIDE", key);
    } else if (mode == "escape") {
        cawindow::WindowEvent e{cawindow::InputKind::Key};
        e.key = e.physicalKey = CA_KEY_ESCAPE; e.scan = 1; e.action = 1; sendInput(e); e.action = 0; sendInput(e);
    } else if (mode == "focus") {
        cawindow::WindowEvent e{cawindow::InputKind::Focus};
        e.action = 0; sendInput(e); e.action = 1; sendInput(e);
    } else if (mode == "switch") {
        pageEval("document.querySelector('.tree-file[data-path=\"Other/Ink.mat\"]').click()");
        pumpUntil([&]{return readText("asset_document") == "Other/Ink.mat";},5000,"switch drag target");
    }
    pointer(tx,ty,0); frameHost.syntheticMouse = false; runFrames(3);
    if (readInt("reference_drag")) fail("E_REF_RELEASE",key);
};
