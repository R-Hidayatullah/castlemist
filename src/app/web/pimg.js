'use strict';

function openWorldMap(id, map = 0) {
    const dialog = node('dialog', null, 'pimg-dialog world-dialog');
    dialog.setAttribute('aria-label', 'World maps');
    const header = node('div', null, 'world-toolbar');
    const close = node('button', null, 'btn icon');
    close.setAttribute('aria-label', 'Close world map');
    close.append(icon('x-lg'));
    close.onclick = () => dialog.close();
    const world = node('select', null, 'form-select');
    world.setAttribute('aria-label', 'World map');
    world.add(new Option('Tyria', 1));
    world.add(new Option('The Mists', 2));
    world.value = String(id);
    const panel = node('div');
    let controller;
    function load(selection = {}) {
        controller?.abort();
        controller = new AbortController();
        panel.replaceChildren();
        pimgPreview(panel, Number(world.value), controller.signal, true, selection, load);
    }
    world.onchange = () => load();
    header.append(node('strong', 'World maps'), world, close);
    dialog.append(header, panel);
    dialog.onclose = () => { controller.abort(); dialog.remove(); };
    dialog.onclick = e => { if (e.target === dialog) dialog.close(); };
    document.body.append(dialog);
    dialog.showModal();
    load({map});
}

// Keep the canvas viewport-sized, even at full continent resolution.
async function pimgPreview(panel, id, signal, world = false, selection = {}, load) {
    const route = world ? 'api/world' : 'api/pimg';
    const query = '?id=' + id + (selection.map ? '&map=' + selection.map : '') +
        (selection.floor == null ? '' : '&floor=' + selection.floor);
    const host = node('div');
    const section = node('section', 'Reading page table…', 'model-preview pimg-preview');
    host.append(section);
    if (!world) panel.append(node('h2', 'PIMG atlas'));
    panel.append(host);
    let info;
    try {
        info = await (await request(route + query, signal)).json();
    } catch (error) {
        if (!signal.aborted) {
            section.textContent = error.message;
            if (world && selection.inline) {
                host.remove();
                return false;
            }
            if (world) {
                const back = node('button', 'Return to world map', 'btn');
                back.onclick = () => load();
                section.append(back);
            }
        }
        return;
    }
    if (signal.aborted) return;
    const {views, overlay} = info;
    const canvas = node('canvas');
    canvas.tabIndex = 0;
    canvas.setAttribute('aria-label', 'Atlas. Drag or use arrow keys to pan. Pinch, scroll or use + and − to zoom.');
    const ctx = canvas.getContext('2d');
    const stage = node('div', null, 'model-stage');
    const tools = node('div', null, 'preview-tools');
    const options = node('div', null, 'pimg-options');
    const note = node('small', null, 'pimg-note');
    const summary = node('small');
    const dialog = node('dialog', null, 'pimg-dialog');
    dialog.setAttribute('aria-label', 'PIMG atlas · Base ID ' + id);
    if (!world) document.body.append(dialog);
    const icons = new Map();
    const cache = new Map();
    const pointers = new Map();
    let view = views[0], zoom = 1, cx = view.w / 2, cy = view.h / 2;
    let layers = selection.layers ?? overlay?.defaults, hover, frame, loading, bytes = 0, failed = false;
    const budget = 64 * 1024 * 1024;

    function redraw() {
        if (!frame && !signal.aborted) frame = requestAnimationFrame(draw);
    }
    function picker(title, labels) {
        const select = node('select', null, 'form-select');
        select.setAttribute('aria-label', title);
        labels.forEach((label, i) => select.add(new Option(label, i)));
        options.append(select);
        return select;
    }
    function button(title, symbol, action) {
        const b = node('button', null, 'btn icon');
        b.setAttribute('aria-label', title);
        b.title = title;
        b.append(icon(symbol));
        b.onclick = action;
        return b;
    }
    function reset() {
        if (selection.inline) {
            focus = initial;
            hover = null;
            if (failed) discard();
            redraw();
            return;
        }
        if (selection.map) return load({layers});
        zoom = 1;
        cx = view.w / 2;
        cy = view.h / 2;
        jump.value = '0';
        hover = null;
        if (failed) discard();
        redraw();
    }
    function discard() {
        loading?.abort();
        loading = null;
        for (const tile of cache.values()) tile.bitmap?.close();
        cache.clear();
        bytes = 0;
        failed = false;
    }
    const viewPicker = picker('PIMG layer', views.map(v => v.name + ' · ' + v.w + ' × ' + v.h));
    const channels = picker('Channels', ['RGB', 'Composite', 'Alpha', 'Red', 'Green', 'Blue']);
    channels.onchange = () => { discard(); redraw(); };
    viewPicker.hidden = channels.hidden = world;
    const jump = picker('Go to area', [id === 2 ? 'All Mists' : 'All Tyria']);
    const floor = picker('Map floor', []);
    if (world) {
        const groups = new Map();
        for (const area of overlay.areas) {
            const label = area.group || 'Open world';
            if (!groups.has(label)) {
                const group = node('optgroup');
                group.label = label;
                jump.append(group);
                groups.set(label, group);
            }
            groups.get(label).append(new Option(area.name, area.id));
        }
        jump.value = String(selection.map || 0);
        jump.onchange = () => load({map: Number(jump.value), layers});
        for (const f of overlay.floors) floor.add(new Option(f.name, f.number));
        floor.value = String(overlay.floor);
        floor.disabled = overlay.floors.length < 2;
        floor.onchange = () => load({map: selection.map, floor: Number(floor.value), layers,
            position: {x: cx * view.units, y: cy * view.units, zoom}});
    }
    const area = selection.map && overlay.marks.find(m => m.map === selection.map &&
        overlay.styles[m.kind].kind === 'map' && m.bounds.length === 2);
    // A name can have several placements. Only highlight an unambiguous
    // match on this map. The map rectangle itself comes from the archive.
    const places = selection.place ? overlay.marks.filter(m => m.map === selection.map &&
        m.name === selection.place && ['landmark','waypoint','vista','sector'].includes(overlay.styles[m.kind].kind)) : [];
    const place = places.length === 1 && places[0];
    const initial = place ? {bounds: [[place.x-340,place.y-200],[place.x+340,place.y+200]]} : area;
    let focus = initial;
    if (selection.position) {
        cx = selection.position.x / view.units;
        cy = selection.position.y / view.units;
        zoom = selection.position.zoom;
        focus = null;
    }
    const filters = node('details');
    filters.append(node('summary', 'Map overlays'));
    for (const [i, label] of (overlay?.layers || []).entries()) {
        if (id === 1 && i === overlay.objectives) continue;
        if (id === 2 && (i === overlay.hearts || i === overlay.coverage)) continue;
        const row = node('label');
        const check = node('input');
        check.type = 'checkbox';
        check.checked = !!(layers & (1 << i));
        check.onchange = () => {
            layers ^= 1 << i;
            redraw();
        };
        row.append(check, label);
        filters.append(row);
    }
    options.append(filters);
    function showOptions() {
        jump.hidden = floor.hidden = !world || !overlay.areas.length;
        filters.hidden = !world || !overlay.marks.length;
        note.hidden = !world;
    }
    showOptions();
    viewPicker.onchange = () => {
        discard();
        view = views[Number(viewPicker.value)];
        showOptions();
        reset();
    };
    const expand = button('Expand atlas', 'arrows-fullscreen', () => {
        if (dialog.open) return dialog.close();
        dialog.append(section);
        expand.replaceChildren(icon('fullscreen-exit'));
        expand.setAttribute('aria-label', expand.title = 'Exit expanded atlas');
        dialog.showModal();
        redraw();
    });
    dialog.onclose = () => {
        if (signal.aborted) return;
        host.prepend(section);
        expand.replaceChildren(icon('arrows-fullscreen'));
        expand.setAttribute('aria-label', expand.title = 'Expand atlas');
        expand.focus({preventScroll: true});
        redraw();
    };
    dialog.onclick = e => { if (e.target === dialog) dialog.close(); };
    tools.append(summary, button('Zoom out', 'zoom-out', () => magnify(.7)),
        button('Zoom in', 'zoom-in', () => magnify(1 / .7)),
        button('Fit atlas', 'arrow-counterclockwise', reset), expand);
    const tooltip = node('div', null, 'map-tooltip');
    tooltip.hidden = true;
    stage.append(canvas, tooltip);
    expand.hidden = world;
    if (world) {
        if (!selection.inline) {
            const header = panel.parentElement.querySelector('.world-toolbar');
            header.insertBefore(options, header.lastChild);
        }
        tools.insertBefore(note, summary.nextSibling);
        section.replaceChildren(stage, tools);
        signal.addEventListener('abort', () => options.remove(), {once: true});
    } else section.replaceChildren(stage, tools, options, note);
    if (!world) host.append(node('small', 'Drag to pan · Pinch or scroll to zoom', 'model-hint'));
    const observer = new ResizeObserver(redraw);
    observer.observe(canvas);
    signal.addEventListener('abort', () => {
        observer.disconnect();
        cancelAnimationFrame(frame);
        discard();
        for (const icon of icons.values()) icon.close();
        dialog.remove();
    }, {once: true});

    async function loadIcons() {
        const data = await (await request(route + '/icons' + query, signal)).arrayBuffer();
        const reader = new DataView(data);
        for (let pos = 0; pos < data.byteLength;) {
            const file = reader.getUint32(pos, true);
            const w = reader.getUint32(pos + 4, true), h = reader.getUint32(pos + 8, true);
            pos += 12;
            const pixels = new Uint8ClampedArray(data, pos, w*h*4);
            pos += pixels.length;
            const image = await createImageBitmap(new ImageData(pixels, w, h));
            if (signal.aborted) { image.close(); return; }
            icons.set(file, image);
        }
        redraw();
    }
    if (world) loadIcons().catch(() => redraw()); // Glyphs remain available on an incomplete archive.

    function fit() { return Math.min(canvas.clientWidth / view.w, canvas.clientHeight / view.h); }
    function magnify(factor, x = 0, y = 0) {
        const next = Math.max(.1, Math.min(1024, zoom * factor));
        const delta = (1 / zoom - 1 / next) / fit();
        cx += x * delta;
        cy += y * delta;
        zoom = next;
        redraw();
    }
    function position(e) {
        const r = canvas.getBoundingClientRect();
        return {x: e.clientX - r.left, y: e.clientY - r.top};
    }
    canvas.onwheel = e => {
        e.preventDefault();
        const p = position(e);
        magnify(e.deltaY < 0 ? 1.25 : .8, p.x - canvas.clientWidth / 2, p.y - canvas.clientHeight / 2);
    };
    canvas.onpointerdown = e => {
        canvas.setPointerCapture(e.pointerId);
        pointers.set(e.pointerId, hover = position(e));
        redraw();
    };
    canvas.onpointermove = e => {
        const p = hover = position(e);
        const old = pointers.get(e.pointerId);
        if (old) {
            pointers.set(e.pointerId, p);
            const other = pointers.size === 2 && [...pointers.values()].find(v => v !== p);
            const scale = fit() * zoom * (other ? 2 : 1);
            cx -= (p.x - old.x) / scale;
            cy -= (p.y - old.y) / scale;
            if (other) {
                const distance = v => Math.hypot(v.x - other.x, v.y - other.y);
                if (distance(old) > 1) magnify(distance(p) / distance(old),
                    (p.x + other.x - canvas.clientWidth) / 2, (p.y + other.y - canvas.clientHeight) / 2);
            }
        }
        if (old || view.units) redraw();
    };
    canvas.onlostpointercapture = e => pointers.delete(e.pointerId);
    canvas.onpointerleave = e => {
        if (e.pointerType === 'mouse') { hover = null; redraw(); }
    };
    canvas.ondblclick = reset;
    canvas.onkeydown = e => {
        const step = 45 / (fit() * zoom);
        switch (e.key) {
        case 'ArrowLeft': cx -= step; break;
        case 'ArrowRight': cx += step; break;
        case 'ArrowUp': cy -= step; break;
        case 'ArrowDown': cy += step; break;
        case '+': case '=': magnify(1.25); break;
        case '-': magnify(.8); break;
        case '0': reset(); break;
        default: return;
        }
        e.preventDefault();
        redraw();
    };

    // One bounded request at a time. Re-evaluate visibility and priority
    // after each batch instead of queuing a whole continent on first paint.
    async function fetchTiles(indices, edge, mode) {
        const batch = loading = new AbortController();
        const url = route + '/tiles' + query + '&view=' + views.indexOf(view) +
            '&size=' + edge + '&pages=' + indices.join(',');
        try {
            const data = await (await request(url, batch.signal)).arrayBuffer();
            const reader = new DataView(data);
            let offset = 0;
            for (const i of indices) {
                const w = reader.getUint32(offset, true), h = reader.getUint32(offset + 4, true);
                offset += 8;
                const length = w * h * 4;
                let bitmap;
                if (length) {
                    const pixels = new Uint8ClampedArray(data, offset, length);
                    if (!world || i < view.backgroundCount) channelsFor(pixels, mode);
                    bitmap = await createImageBitmap(new ImageData(pixels, w, h));
                    offset += length;
                }
                if (batch.signal.aborted) { bitmap?.close(); return; }
                const old = cache.get(i);
                old?.bitmap?.close();
                bytes += length - (old?.length || 0);
                cache.set(i, {bitmap, length, edge});
            }
        } catch {
            if (!batch.signal.aborted) failed = true;
        } finally {
            if (loading === batch) { loading = null; redraw(); }
        }
    }

    function channelsFor(pixels, mode) {
        if (mode === 1) return;
        const channel = [0, 0, 3, 0, 1, 2][mode];
        for (let i = 0; i < pixels.length; i += 4) {
            if (mode) pixels[i] = pixels[i + 1] = pixels[i + 2] = pixels[i + channel];
            pixels[i + 3] = 255;
        }
    }

    function draw() {
        frame = 0;
        const w = canvas.clientWidth, h = canvas.clientHeight;
        if (!w || !h) return;
        if (focus) {
            const [[x0, y0], [x1, y1]] = focus.bounds;
            cx = (x0 + x1) / (2 * view.units);
            cy = (y0 + y1) / (2 * view.units);
            zoom = Math.min(1024, .92 * view.units / fit() * Math.min(w / (x1 - x0), h / (y1 - y0)));
            focus = null;
        }
        const ratio = Math.min(2, devicePixelRatio);
        if (canvas.width !== Math.round(w * ratio)) canvas.width = Math.round(w * ratio);
        if (canvas.height !== Math.round(h * ratio)) canvas.height = Math.round(h * ratio);
        ctx.setTransform(1, 0, 0, 1, 0, 0);
        ctx.clearRect(0, 0, canvas.width, canvas.height);
        if (world) {
            const units = fit() * zoom / view.units;
            let next = views[0];
            for (const level of views) if (units >= level.minimum) next = level;
            if (next !== view) {
                // Keep the same continent point under the cursor across art changes.
                cx *= view.units / next.units;
                cy *= view.units / next.units;
                discard();
                view = next;
            }
        }
        const scale = fit() * zoom, mode = Number(channels.value);
        const left = w / 2 - cx * scale, top = h / 2 - cy * scale;
        const tw = view.tw * scale, th = view.th * scale;
        const backgrounds = view.backgroundCount || 0;
        const overview = backgrounds && scale / view.units < view.detailScale;
        const visible = [];
        let visibleBackgrounds = 0;
        view.pages.forEach(([x, y, solid], i) => {
            if (overview && i >= backgrounds) return;
            const span = i < backgrounds ? view.backgroundSpan : 1;
            const a = left + x * tw, b = top + y * th;
            if (a >= w || b >= h || a + tw * span <= 0 || b + th * span <= 0) return;
            const x0 = Math.round(a * ratio), y0 = Math.round(b * ratio);
            const dx = Math.round((a + tw * span) * ratio) - x0;
            const dy = Math.round((b + th * span) * ratio) - y0;
            if (!dx || !dy) return;
            if (solid !== undefined) {
                const rgba = new Uint8ClampedArray([solid & 255, (solid >>> 8) & 255, (solid >>> 16) & 255, solid >>> 24]);
                channelsFor(rgba, mode);
                ctx.fillStyle = 'rgba(' + rgba.slice(0, 3).join(',') + ',' + rgba[3] / 255 + ')';
                ctx.fillRect(x0, y0, dx, dy);
            } else {
                if (i < backgrounds) ++visibleBackgrounds;
                visible.push({i, distance: (a + tw * span / 2 - w / 2) ** 2 + (b + th * span / 2 - h / 2) ** 2});
                const tile = cache.get(i);
                if (tile) {
                    cache.delete(i);
                    cache.set(i, tile);
                    if (!tile.bitmap) return;
                    const clips = i >= backgrounds && view.clips?.[i - backgrounds];
                    if (clips) {
                        ctx.save();
                        ctx.beginPath();
                        for (const [l, t, r, b] of clips) {
                            const x = Math.round(l * dx), y = Math.round(t * dy);
                            ctx.rect(x0 + x, y0 + y, Math.round(r * dx) - x, Math.round(b * dy) - y);
                        }
                        ctx.clip();
                    }
                    ctx.drawImage(tile.bitmap, x0, y0, dx, dy);
                    if (clips) ctx.restore();
                }
            }
        });
        function tileSize(count, span) {
            let edge = 8;
            while (edge < Math.max(tw, th) * ratio * span && edge < 1024) edge *= 2;
            edge = Math.min(edge, Math.max(view.tw, view.th));
            const limit = backgrounds ? budget / 2 : budget;
            while (edge > 8 && count * edge * edge * 4 > limit) edge = Math.floor(edge / 2);
            return edge;
        }
        const baseEdge = tileSize(visibleBackgrounds, view.backgroundSpan || 1);
        const detailEdge = tileSize(visible.length - visibleBackgrounds, 1);
        const wanted = i => i < backgrounds ? baseEdge : detailEdge;
        const missing = visible.filter(({i}) => cache.get(i)?.edge !== wanted(i));
        const bad = visible.filter(({i}) => cache.has(i) && !cache.get(i).bitmap).length;
        if (bytes > budget || cache.size > 12000) {
            const active = new Set(visible.map(p => p.i));
            for (const [i, tile] of cache) {
                if (bytes <= budget && cache.size <= 12000) break;
                if (active.has(i)) continue;
                tile.bitmap?.close();
                bytes -= tile.length;
                cache.delete(i);
            }
        }
        if (missing.length && !loading && !failed) {
            const edge = wanted(missing[0].i);
            const count = Math.min(48, Math.floor(4194304 / (edge * edge)));
            const batch = missing.filter(p => wanted(p.i) === edge).sort((a, b) => a.distance - b.distance);
            fetchTiles(batch.slice(0, count).map(p => p.i), edge, mode);
        }
        const layer = overview ? 'Overview' : ({8:'Regions', 4:'Areas', 2:'Local', 1:'Terrain'})[view.units];
        const progress = missing.length ? (visible.length - missing.length) + '/' + visible.length : '';
        const info = world ? layer + ' · ' + zoom.toFixed(1) + '×' + (progress ? ' · ' + progress : '')
            : Math.round(zoom * 100) + '% · ' + (progress || view.w + ' × ' + view.h);
        summary.textContent = failed ? 'Load failed · Fit to retry' : info +
            (bad ? ' · ' + bad + ' missing' : '');
        if (view.units) {
            ctx.setTransform(ratio, 0, 0, ratio, 0, 0);
            paintMap(w, h, left - view.ox * scale, top - view.oy * scale, scale / view.units);
        }
    }

    function paintMap(w, h, x0, y0, scale) {
        if (!overlay.marks.length) {
            note.textContent = 'Map data missing. Run tools/gw2_api.py --map-overlays and restart the server.';
            return;
        }
        const labels = [], symbols = [], occupied = [];
        let hit, coverage, best = 15;
        for (const m of overlay.marks) {
            const style = overlay.styles[m.kind];
            if (scale < style.min || scale >= style.max) continue;
            const x = x0 + m.x * scale, y = y0 + m.y * scale;
            const heart = style.kind === 'heart';
            const polygon = heart ? overlay.coverage : style.kind === 'sector' ? overlay.borders : -1;
            const nearHeart = heart && hover && (layers & (1 << style.layer)) &&
                Math.hypot(hover.x - x, hover.y - y) < 15;
            if (polygon >= 0 && (nearHeart || (layers & (1 << polygon))) && m.bounds.length >= 3) {
                ctx.beginPath();
                for (const [a, b] of m.bounds) ctx.lineTo(x0 + a * scale, y0 + b * scale);
                ctx.closePath();
                ctx.lineWidth = nearHeart ? 2.5 : 1.5;
                if (heart) {
                    const inside = hover && ctx.isPointInPath(hover.x * canvas.width / w, hover.y * canvas.height / h);
                    if (inside) coverage = {m, style};
                    ctx.fillStyle = nearHeart || inside ? '#ffe82752' : '#ffbf3324';
                    ctx.fill();
                }
                ctx.strokeStyle = nearHeart ? '#ffec31' : heart ? '#ffcf65dc' : '#f8f5e9a0';
                ctx.stroke();
            }
            if (!(layers & (1 << style.layer)) || x < -120 || x > w + 120 || y < -18 || y > h + 18) continue;
            const entry = {m, x, y, style};
            if (style.symbol) {
                symbols.push(entry);
                occupied.push([x, y, 9]);
                const dist = hover ? Math.hypot(hover.x - x, hover.y - y) : Infinity;
                if (dist < best) { best = dist; hit = entry; }
            } else if (m.name) labels.push(entry);
        }
        ctx.lineJoin = 'round';
        ctx.textAlign = 'center';
        ctx.textBaseline = 'middle';
        ctx.strokeStyle = '#10161eed';
        ctx.lineWidth = 3;
        function textAt(text, x, y, color) {
            ctx.fillStyle = '#' + color.toString(16).padStart(6, '0');
            ctx.strokeText(text, x, y);
            ctx.fillText(text, x, y);
        }
        for (const {m, x, y, style} of labels) {
            ctx.font = style.kind === 'sector' ? 'italic 14px Georgia' : 'bold 17px Georgia';
            const half = ctx.measureText(m.name).width / 2;
            if (occupied.some(([a, b, r]) => Math.abs(a - x) < r + half + 5 && Math.abs(b - y) < 20)) continue;
            occupied.push([x, y, half]);
            textAt(m.name, x, y, style.color);
            if (style.kind === 'map' && m.level) {
                ctx.font = 'italic 14px Georgia';
                const range = m.maxLevel > m.level ? m.level + '–' + m.maxLevel : String(m.level);
                textAt(range, x, y + 16, 0xfff8e9);
                occupied.push([x, y + 16, 24]);
            }
        }
        for (const entry of symbols) {
            const {x, y, style} = entry;
            const image = icons.get(entry.m.icon);
            if (image) {
                const side = style.pixels * (hit === entry ? 1.25 : 1);
                ctx.drawImage(image, Math.round(x - side/2), Math.round(y - side/2), side, side);
                continue;
            }
            const size = hit === entry ? 26 : style.kind === 'landmark' ? 13 : 19;
            ctx.font = size + 'px "Segoe UI Symbol", sans-serif';
            textAt(String.fromCodePoint(style.symbol), x, y, style.color);
        }
        if (place) {
            ctx.beginPath();
            ctx.arc(x0 + place.x * scale, y0 + place.y * scale, 23, 0, 2*Math.PI);
            ctx.strokeStyle = '#31261e';
            ctx.lineWidth = 6;
            ctx.stroke();
            ctx.strokeStyle = '#ffdf63';
            ctx.lineWidth = 4;
            ctx.stroke();
        }
        hit ??= coverage;
        tooltip.hidden = !hit;
        if (hit) {
            tooltip.textContent = hit.m.name || hit.style.label;
            tooltip.style.left = Math.max(4, Math.min(hover.x + 22, w - tooltip.offsetWidth - 6)) + 'px';
            tooltip.style.top = Math.max(4, Math.min(hover.y + 16, h - tooltip.offsetHeight - 6)) + 'px';
        }
        note.textContent = hit ? [hit.m.name || hit.style.label, hit.m.level ? 'Level ' + hit.m.level : '']
            .filter(Boolean).join(' · ') : 'Drag to pan. Scroll or pinch to zoom. Point or tap for details.';
    }
    return {place, overlay};
}
