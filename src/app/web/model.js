'use strict';

// The desktop Game 1:1 renderer owns the material programs and GPU resources.
// Keep the camera and playback clock local to each tab.
async function modelPreview(panel, id, signal) {
    const host = node('div');
    const section = node('section', null, 'model-preview');
    const message = node('div', 'Loading Game 1:1 shaders…', 'model-message');
    message.setAttribute('role', 'status');
    section.append(message);
    host.append(section);
    panel.append(node('h2', 'Game 1:1 · Model preview'), host);
    let info;
    try {
        info = await (await request('api/model?id=' + id, signal)).json();
    } catch (error) {
        if (!signal.aborted) message.textContent = error.message;
        return;
    }
    if (signal.aborted) return;

    function label(button, symbol, title) {
        button.title = title;
        button.setAttribute('aria-label', title);
        button.replaceChildren(icon(symbol));
    }
    function control(symbol, title, action) {
        const button = node('button', null, 'btn icon');
        label(button, symbol, title);
        button.onclick = action;
        return button;
    }

    const dialog = node('dialog', null, 'model-dialog');
    dialog.setAttribute('aria-label', 'Game 1:1 · Base ID ' + id);
    document.body.append(dialog);
    const stage = node('div', null, 'model-stage');
    const canvas = node('canvas');
    canvas.width = canvas.height = 384;
    canvas.tabIndex = 0;
    canvas.setAttribute('aria-label', 'Model preview. Drag or use arrow keys to orbit. Pinch, scroll or use + and − to zoom.');
    const context = canvas.getContext('2d', {alpha: false});
    const tools = node('div', null, 'preview-tools');
    const expand = control('arrows-fullscreen', 'Expand preview', () => {
        if (dialog.open) return dialog.close();
        dialog.append(section);
        label(expand, 'fullscreen-exit', 'Exit expanded preview');
        dialog.showModal();
        redraw();
    });
    dialog.onclose = () => {
        if (signal.aborted) return;
        host.append(section);
        label(expand, 'arrows-fullscreen', 'Expand preview');
        expand.focus({preventScroll: true});
        redraw();
    };
    dialog.onclick = event => { if (event.target === dialog) dialog.close(); };
    const reset = control('arrow-counterclockwise', 'Reset view', resetView);
    tools.append(control('zoom-out', 'Zoom out', () => magnify(1.2)),
        control('zoom-in', 'Zoom in', () => magnify(1 / 1.2)), reset, expand);
    const summary = node('small', info.status.split(' -- ')[0]);
    summary.title = info.status;
    tools.prepend(summary);
    stage.append(canvas, message);
    section.append(stage, tools);
    const hint = node('small', 'Drag to orbit · Pinch or scroll to zoom', 'model-hint');
    host.append(hint);

    const clips = node('select', null, 'form-select');
    clips.setAttribute('aria-label', 'Animation clip');
    clips.add(new Option('Bind pose', -1));
    info.clips.forEach((clip, index) => {
        const name = clip.name.trim() || 'Clip ' + (index + 1);
        clips.add(new Option(name + (clip.duration > 0 ? ' · ' + clip.duration.toFixed(2) + ' s' : ''), index));
    });
    let first = info.clips.findIndex(clip => clip.duration > 0 && /idle/i.test(clip.name));
    if (first < 0) first = info.clips.findIndex(clip => clip.duration > 0 && !/zeropose/i.test(clip.name));
    const play = control('play-fill', 'Play animation', () => {
        if (clips.value === '-1' && !info.effects && first >= 0) {
            clips.value = first;
            choose(true);
        } else setPlaying(!playing);
    });
    const seek = node('input');
    seek.type = 'range';
    seek.min = 0;
    seek.step = 'any';
    seek.setAttribute('aria-label', 'Animation time');
    if (info.clips.length || info.effects) {
        const bar = node('div', null, 'model-animation');
        bar.append(play, info.clips.length ? clips : 'Shader effects', seek);
        section.append(bar);
    }

    let yaw = 0, pitch = 0, zoom = 1, seconds = 0, duration = 0;
    let playing = false, lastTick = 0, visible = false, busy = false, dirty = true, timer, settling;
    const pointers = new Map();
    function setPlaying(on) {
        playing = on;
        lastTick = performance.now();
        label(play, on ? 'pause-fill' : 'play-fill', on ? 'Pause animation' : 'Play animation');
        redraw();
    }
    function choose(animate) {
        seconds = 0;
        duration = info.clips[clips.value]?.duration || 0;
        seek.hidden = duration <= 0;
        seek.max = duration;
        seek.value = 0;
        play.disabled = !duration && !info.effects && !(clips.value === '-1' && first >= 0);
        setPlaying(animate && duration > 0);
    }
    clips.onchange = () => choose(true);
    seek.oninput = () => {
        seconds = Number(seek.value);
        interact();
        setPlaying(false);
    };
    choose(false);

    // Only one request in flight. Coalesce pointer moves, then replace the
    // smaller interactive image with a full-size lossless frame at rest.
    function redraw() {
        dirty = true;
        schedule();
    }
    function interact() {
        clearTimeout(settling);
        settling = setTimeout(() => {
            settling = undefined;
            redraw();
        }, 150);
    }
    function schedule() {
        if (busy || signal.aborted || !visible || document.hidden || (!dirty && !playing)) return;
        clearTimeout(timer);
        timer = setTimeout(draw, dirty ? 0 : Math.max(0, 50 - (performance.now() - lastTick)));
    }
    async function draw() {
        if (signal.aborted || !visible || document.hidden) return;
        busy = true;
        dirty = false;
        const now = performance.now();
        if (playing) {
            seconds = (seconds + (now - lastTick) / 1000) % 86400;
            if (duration) seek.value = seconds % duration;
        }
        lastTick = now;
        const size = playing || pointers.size || settling ? 384 : dialog.open ? 1024 : 768;
        const query = new URLSearchParams({id, size, yaw, pitch, zoom, clip: clips.value, time: seconds});
        try {
            const response = await request('api/model/frame?' + query, signal);
            const bitmap = await createImageBitmap(await response.blob());
            if (!signal.aborted) {
                if (canvas.width !== size) canvas.width = canvas.height = size;
                context.drawImage(bitmap, 0, 0);
                message.hidden = true;
            }
            bitmap.close();
        } catch (error) {
            if (signal.aborted) return;
            setPlaying(false);
            dirty = false;
            message.hidden = false;
            const retry = node('button', 'Retry');
            retry.onclick = redraw;
            message.replaceChildren(error.message, retry);
        } finally {
            busy = false;
            schedule();
        }
    }
    function resume() {
        lastTick = performance.now();
        schedule();
    }
    const observer = new IntersectionObserver(([entry]) => {
        visible = entry.isIntersecting;
        resume();
    });
    observer.observe(stage);
    document.addEventListener('visibilitychange', resume, {signal});
    signal.addEventListener('abort', () => {
        observer.disconnect();
        clearTimeout(timer);
        clearTimeout(settling);
        dialog.remove();
    }, {once: true});

    function resetView() {
        yaw = pitch = 0;
        zoom = 1;
        redraw();
    }
    function magnify(factor) {
        zoom = Math.max(.15, Math.min(5, zoom * factor));
        redraw();
    }
    function orbit(x, y) {
        yaw = (yaw + x) % (2 * Math.PI);
        pitch = (pitch + y) % (2 * Math.PI);
        redraw();
    }
    function distance() {
        const [a, b] = pointers.values();
        return Math.max(1, Math.hypot(a.clientX - b.clientX, a.clientY - b.clientY));
    }
    canvas.onpointerdown = event => {
        if (event.button !== 0 || pointers.size === 2) return;
        canvas.setPointerCapture(event.pointerId);
        pointers.set(event.pointerId, event);
    };
    canvas.onpointermove = event => {
        const prev = pointers.get(event.pointerId);
        if (!prev) return;
        const span = pointers.size === 2 && distance();
        pointers.set(event.pointerId, event);
        if (span) magnify(span / distance());
        else {
            const scale = Math.PI / canvas.clientWidth;
            orbit((event.clientX - prev.clientX) * scale, (event.clientY - prev.clientY) * scale);
        }
    };
    canvas.onlostpointercapture = event => {
        if (pointers.delete(event.pointerId) && !pointers.size) redraw();
    };
    canvas.onwheel = event => {
        event.preventDefault();
        interact();
        magnify(Math.exp(Math.sign(event.deltaY) * .12));
    };
    canvas.onkeydown = event => {
        switch (event.key) {
        case 'ArrowRight': orbit(.15, 0); break;
        case 'ArrowLeft': orbit(-.15, 0); break;
        case 'ArrowUp': orbit(0, -.15); break;
        case 'ArrowDown': orbit(0, .15); break;
        case '+': case '=': magnify(1 / 1.2); break;
        case '-': magnify(1.2); break;
        case 'Home': resetView(); break;
        default: return;
        }
        event.preventDefault();
    };
}
