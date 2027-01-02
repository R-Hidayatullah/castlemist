'use strict';

const $ = id => document.getElementById(id);
const format = n => n.toLocaleString('en-US');
function node(tag, text, style) {
    const element = document.createElement(tag);
    if (text != null) element.textContent = text;
    if (style) element.className = style;
    return element;
}

function icon(name) {
    const ns = 'http://www.w3.org/2000/svg';
    const svg = document.createElementNS(ns, 'svg');
    const use = document.createElementNS(ns, 'use');
    use.setAttribute('href', 'icons.svg#' + name);
    svg.setAttribute('aria-hidden', 'true');
    svg.append(use);
    return svg;
}
document.querySelectorAll('[data-icon]').forEach(el => el.append(icon(el.dataset.icon)));

function size(bytes) {
    const unit = Math.min(3, Math.floor(Math.log2(bytes || 1) / 10));
    const n = bytes / 1024 ** unit;
    return format(Number(n.toFixed(unit && n < 100 ? 1 : 0))) + ' ' + ['B', 'KiB', 'MiB', 'GiB'][unit];
}

async function request(url, signal) {
    const response = await fetch(url, {signal});
    if (!response.ok) throw new Error(await response.text());
    return response;
}

async function texture(item, frame, signal) {
    try {
        const response = await request('api/texture?id=' + item.id, signal);
        const pixels = await response.arrayBuffer();
        if (signal.aborted) return;
        const view = new DataView(pixels);
        const canvas = node('canvas');
        canvas.width = view.getUint32(0, true);
        canvas.height = view.getUint32(4, true);
        const image = new ImageData(new Uint8ClampedArray(pixels, 8), canvas.width, canvas.height);
        canvas.getContext('2d').putImageData(image, 0, 0);
        canvas.setAttribute('aria-label', 'Texture preview');
        frame.replaceChildren(canvas);
    } catch {
        if (!signal.aborted) frame.textContent = 'Texture preview unavailable';
    }
}

function stepButton(direction, label) {
    const button = node('button', null, 'btn icon');
    button.setAttribute('aria-label', label);
    button.title = label;
    button.append(icon('chevron-' + direction));
    return button;
}

function soundPreview(panel, id, detail, signal) {
    const section = node('section', null, 'sound-preview');
    const controls = node('div');
    panel.append(node('h2', 'Sound preview'), section);
    section.append(controls);
    let player, loading;
    function stop() {
        loading?.abort();
        if (player) {
            player.pause();
            player.removeAttribute('src');
            player.load();
            player = null;
        }
    }
    signal.addEventListener('abort', stop, {once: true});

    function clips(base, list) {
        controls.replaceChildren();
        if (!list?.length) {
            controls.textContent = 'No playable clips found in this file.';
            return;
        }
        const select = node('select', null, 'form-select');
        select.setAttribute('aria-label', 'Sound clip');
        list.forEach((clip, i) => {
            const label = 'Clip ' + (i + 1) + ' · ' + clip.codec + ' · ' + size(clip.bytes);
            select.add(new Option(label, i + 1));
        });
        const error = node('small', null, 'play-error');
        player = node('audio');
        player.controls = true;
        player.preload = 'none';
        player.setAttribute('aria-label', 'Play selected clip');
        player.onerror = () => { error.textContent = 'This browser could not play the selected clip.'; };
        select.onchange = () => {
            error.textContent = '';
            player.pause();
            player.src = 'api/audio?id=' + base + '&clip=' + select.value;
        };
        controls.append(list.length === 1 ? select.options[0].text : select, player, error);
        select.onchange();
    }

    const sources = detail.sources;
    if (!sources) return clips(id, detail.clips);
    if (!sources.length) {
        controls.textContent = 'No samples from this sound script could be resolved.';
        return;
    }
    // A shared script may have thousands of sources. Load only the active bank.
    const picker = node('div', null, 'preview-tools');
    const input = node('input', null, 'form-control');
    input.type = 'number';
    input.min = 1;
    input.max = sources.length;
    input.setAttribute('aria-label', 'Sample number');
    const prev = stepButton('left', 'Previous sample');
    const next = stepButton('right', 'Next sample');
    const sourceName = node('small');
    picker.append(prev, 'Sample', input, 'of ' + format(sources.length), next);
    section.prepend(picker, sourceName);
    async function choose(index) {
        stop();
        index = Math.max(0, Math.min(sources.length - 1, Math.trunc(index)));
        input.value = index + 1;
        prev.disabled = index === 0;
        next.disabled = index === sources.length - 1;
        const source = sources[index];
        sourceName.textContent = 'File ID ' + source.file + ' · Base ID ' + source.id;
        controls.textContent = 'Loading sample…';
        loading = new AbortController();
        const pending = loading.signal;
        try {
            const sample = await (await request('api/entry?id=' + source.id, pending)).json();
            if (!pending.aborted) clips(source.id, sample.clips);
        } catch {
            if (!pending.aborted) controls.textContent = 'Could not load this sample.';
        }
    }
    prev.onclick = () => choose(Number(input.value) - 2);
    next.onclick = () => choose(Number(input.value));
    input.onchange = () => choose(Number(input.value) - 1);
    input.onkeydown = event => { if (event.key === 'Enter') input.blur(); };
    choose(0);
}
