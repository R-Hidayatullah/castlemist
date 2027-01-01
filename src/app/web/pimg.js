'use strict';

// Keep the canvas viewport-sized, even for a 40,960 x 57,344 atlas.
async function pimgPreview(panel, id, signal) {
    const host = node('div');
    const section = node('section', 'Reading page table…', 'model-preview pimg-preview');
    host.append(section);
    panel.append(node('h2', 'PIMG atlas'), host);
    let info;
    try {
        info = await (await request('api/pimg?id=' + id, signal)).json();
    } catch (error) {
        if (!signal.aborted) section.textContent = error.message;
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
    document.body.append(dialog);
    const cache = new Map();
    const pointers = new Map();
    let view = views[0], zoom = 1, cx = view.w / 2, cy = view.h / 2;
    let layers = overlay?.defaults, hover, frame, loading, bytes = 0, failed = false;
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
    const maps = overlay?.marks.filter(m => overlay.styles[m.kind].kind === 'map' && m.bounds.length === 2)
        .sort((a, b) => a.name.localeCompare(b.name)) || [];
    const jump = picker('Go to area', ['All Tyria', ...maps.map(m => m.name)]);
    jump.onchange = () => {
        const map = maps[Number(jump.value) - 1];
        if (!map) return reset();
        const [[x0, y0], [x1, y1]] = map.bounds;
        cx = (x0 + x1) / (2 * view.units) - view.ox;
        cy = (y0 + y1) / (2 * view.units) - view.oy;
        zoom = Math.min(1024, .92 * view.units / fit() *
            Math.min(canvas.clientWidth / (x1 - x0), canvas.clientHeight / (y1 - y0)));
        hover = null;
        redraw();
    };
    const filters = node('details');
    filters.append(node('summary', 'Map overlays'));
    for (const [i, label] of (overlay?.layers || []).entries()) {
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
        jump.hidden = filters.hidden = !view.units || !maps.length;
        note.hidden = !view.units && !view.notice;
        note.textContent = view.notice || '';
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
    stage.append(canvas);
    section.replaceChildren(stage, tools, options, note);
    host.append(node('small', 'Drag to pan · Pinch or scroll to zoom', 'model-hint'));
    const observer = new ResizeObserver(redraw);
    observer.observe(canvas);
    signal.addEventListener('abort', () => {
        observer.disconnect();
        cancelAnimationFrame(frame);
        discard();
        dialog.remove();
    }, {once: true});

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
        const url = 'api/pimg/tiles?id=' + id + '&view=' + viewPicker.value +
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
                    channelsFor(pixels, mode);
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
        const ratio = Math.min(2, devicePixelRatio);
        if (canvas.width !== Math.round(w * ratio)) canvas.width = Math.round(w * ratio);
        if (canvas.height !== Math.round(h * ratio)) canvas.height = Math.round(h * ratio);
        ctx.setTransform(1, 0, 0, 1, 0, 0);
        ctx.clearRect(0, 0, canvas.width, canvas.height);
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
        summary.textContent = failed ? 'Load failed · Fit to retry' : Math.round(zoom * 100) + '% · ' +
            (missing.length ? (visible.length - missing.length) + '/' + visible.length : view.w + ' × ' + view.h) +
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
            if (polygon >= 0 && (layers & (1 << polygon)) && m.bounds.length >= 3) {
                ctx.beginPath();
                for (const [a, b] of m.bounds) ctx.lineTo(x0 + a * scale, y0 + b * scale);
                ctx.closePath();
                ctx.lineWidth = 1.5;
                if (heart) {
                    const inside = hover && ctx.isPointInPath(hover.x * canvas.width / w, hover.y * canvas.height / h);
                    if (inside) coverage = {m, style};
                    ctx.fillStyle = inside ? '#ffbf3361' : '#ffbf332e';
                    ctx.fill();
                }
                ctx.strokeStyle = heart ? '#ffcf65dc' : '#f8f5e9a0';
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
            ctx.font = style.kind === 'sector' ? 'bold 14px Georgia' : 'bold 17px Georgia';
            const half = ctx.measureText(m.name).width / 2;
            if (occupied.some(([a, b, r]) => Math.abs(a - x) < r + half + 5 && Math.abs(b - y) < 20)) continue;
            occupied.push([x, y, half]);
            textAt(m.name, x, y, style.color);
        }
        for (const entry of symbols) {
            const {x, y, style} = entry;
            const size = hit === entry ? 26 : style.kind === 'landmark' ? 13 : 19;
            ctx.font = size + 'px "Segoe UI Symbol", sans-serif';
            textAt(String.fromCodePoint(style.symbol), x, y, style.color);
        }
        hit ??= coverage;
        note.textContent = hit ? [hit.m.name || hit.style.label, hit.m.level ? 'Level ' + hit.m.level : '']
            .filter(Boolean).join(' · ') : 'Choose an area or zoom in to see markers. Point or tap for details.';
    }
}
