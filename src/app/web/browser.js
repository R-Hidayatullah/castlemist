'use strict';

const desktop = matchMedia('(min-width: 1200px)');
const compact = matchMedia('(max-width: 575px)');
const state = {type: '', named: '', sort: 'base', order: 'asc', page: 1};
let archive, pageCount, selected, searchTimer, listing, preview;

const types = new Map([
    ['texture', ['Textures', 'images', 'picture']],
    ['packfile', ['Packfiles', 'box', 'pack']],
    ['binary', ['Binary', 'file-earmark-binary', '']],
    ['dds', ['DDS', 'image', 'picture']],
    ['strs', ['Strings', 'file-earmark-text', 'document']],
    ['text', ['Text', 'file-earmark-text', 'document']]
]);
function kind(type) {
    if (types.has(type)) return types.get(type);
    const name = type.toUpperCase();
    if (['png', 'webp', 'jpeg', 'bmp', 'gif'].includes(type)) return [name, 'image', 'picture'];
    if (['wav', 'mp3', 'ogg', 'asnd', 'flac', 'audio'].includes(type)) return [name, 'music-note-beamed', 'sound'];
    if (['js', 'json', 'xml', 'html', 'css'].includes(type)) return [name, 'braces', 'document'];
    return [name || 'File', 'file-earmark', ''];
}

function typeLabel(type) {
    if (type === 'texture') return 'Texture';
    if (type === 'packfile') return 'Packfile';
    return kind(type)[0];
}

function fileIcon(type, container) {
    const [, symbol, color] = kind(['ASND', 'AMSP', 'ABNK'].includes(container) ? 'audio' : type);
    const wrapper = node('span', null, 'file-icon ' + color);
    wrapper.append(icon(container === 'MODL' ? 'box-seam' : symbol));
    return wrapper;
}

function status(online) {
    $('status').classList.toggle('online', online);
    $('status').textContent = online ? (location.hostname === '127.0.0.1' ? 'Local server' : 'LAN server') : 'Disconnected';
}

function message(text, label, action) {
    const notice = $('notice');
    notice.hidden = false;
    notice.replaceChildren(text);
    const button = node('button', label);
    button.onclick = action;
    notice.append(button);
}

// Move the actual panel into a native modal on small screens. This keeps its
// state, gives touch users a backdrop and lets the browser manage focus.
function openPanel(id) {
    const drawer = $('drawer');
    drawer.append($(id));
    drawer.showModal();
}

function toggleInspector(show) {
    $('inspector').hidden = !show;
    $('inspect').setAttribute('aria-pressed', show);
    if (!show) preview?.abort();
    else if (selected) showDetail(selected);
}

$('menu').onclick = () => openPanel('sidebar');
$('inspect').onclick = () => toggleInspector($('inspector').hidden);
$('drawer').onclick = event => {
    if (event.target === $('drawer')) $('drawer').close();
};
$('drawer').onclose = () => {
    if ($('drawer').contains($('sidebar'))) $('workspace').prepend($('sidebar'));
    else {
        if (!desktop.matches) preview?.abort();
        $('workspace').append($('inspector'));
    }
};
document.querySelectorAll('.close-panel').forEach(button => {
    button.onclick = () => $('drawer').open ? $('drawer').close() : toggleInspector(false);
});
desktop.onchange = () => {
    $('drawer').close();
    $('inspector').hidden = false;
    if (desktop.matches) {
        if (selected) toggleInspector(true);
        else $('rows').firstChild?.click();
    } else preview?.abort();
};
matchMedia('(min-width: 800px)').onchange = () => {
    if ($('drawer').contains($('sidebar'))) $('drawer').close();
};

function theme(mode) {
    document.documentElement.dataset.bsTheme = mode;
    $('theme').replaceChildren(icon(mode === 'dark' ? 'sun' : 'moon'));
}
$('theme').onclick = () => {
    theme(document.documentElement.dataset.bsTheme === 'dark' ? 'light' : 'dark');
    try { localStorage.setItem('theme', document.documentElement.dataset.bsTheme); } catch {}
};
try { if (localStorage.getItem('theme') === 'light') theme('light'); } catch {}

function category(title, count, symbol, color = '', type = '', named = '') {
    const button = node('button');
    const mark = icon(symbol);
    if (color) mark.classList.add(color);
    button.append(mark, title, node('small', format(count)));
    button.setAttribute('aria-current', state.type === type && state.named === named);
    button.onclick = () => {
        state.type = type;
        state.named = named;
        $('title').textContent = title;
        $('container').value = '';
        $('drawer').close();
        document.querySelectorAll('#categories button').forEach(b => b.setAttribute('aria-current', b === button));
        load(1);
    };
    $('categories').append(button);
}

function resetFilters() {
    $('query').value = '';
    $('categories').firstChild.click();
}

async function start() {
    try {
        archive = await (await request('api/archive')).json();
        status(true);
        $('archive').textContent = $('source-name').textContent = archive.archive;
        $('source-info').textContent = size(archive.bytes) + ' · Read only';
        document.title = archive.archive + ' · Castlemist';
        category('All files', archive.total, 'files');
        if (archive.named) category('Named files', archive.named, 'tag', '', '', '1');
        if (archive.models) category('Models', archive.models, 'box-seam', 'pack', 'model');
        if (archive.pimgs) category('PIMG atlases', archive.pimgs, 'images', 'picture', 'pimg');
        if (archive.sounds) category('Sounds', archive.sounds, 'music-note-beamed', 'sound', 'audio');
        $('categories').append(node('h2', 'World maps'));
        for (const [id, title] of [[1, 'Tyria'], [2, 'The Mists']]) {
            const button = node('button');
            button.append(icon('images'), title);
            button.onclick = () => {
                $('drawer').close();
                openWorldMap(id);
            };
            $('categories').append(button);
        }
        if (archive.indexed) {
            $('categories').append(node('h2', 'File types'));
            const groups = Object.entries(archive.types).sort((a, b) => b[1] - a[1]);
            for (const [type, count] of groups) {
                const [title, symbol, color] = kind(type);
                category(title, count, symbol, color, type);
            }
        } else {
            document.body.classList.add('unindexed');
            $('categories').append(node('p', 'Build a matching index in Castlemist to filter by type and container.'));
        }
        for (const code of archive.containers.sort()) $('container').add(new Option(code, code));
        $('container').parentElement.hidden = !archive.containers.length;
        layout();
        const params = new URLSearchParams(location.search);
        const base = params.get('base');
        if (/^[1-9]\d{0,9}$/.test(base)) $('query').value = 'base:' + base;
        await load(1);
        if (base && !desktop.matches && $('query').value) $('rows').firstChild?.click();
        const world = Number(params.get('world'));
        const map = Number(params.get('map'));
        if (world === 1 || world === 2) openWorldMap(world, Number.isSafeInteger(map) && map > 0 ? map : 0);
    } catch {
        status(false);
        message('Cannot reach the archive. Check that the server is running.', 'Retry', () => location.reload());
    }
}

function layout() {
    $('container').options[0].text = compact.matches ? 'Container' : 'All containers';
    $('query').placeholder = archive?.named
        ? (compact.matches ? 'Search name or ID' : 'Search by name, base ID or file ID')
        : (compact.matches ? 'Base or file ID' : 'Search by base ID or file ID');
}
compact.onchange = layout;

function select(row, item) {
    $('rows').querySelector('.selected')?.classList.remove('selected');
    row.classList.add('selected');
    selected = item;
    $('inspector').hidden = false;
    if (!desktop.matches) openPanel('inspector');
    toggleInspector(true);
}

function fileRow(item) {
    const row = node('tr');
    const cell = node('td');
    const button = node('button', null, 'id');
    const title = node('span', item.id);
    const subtitle = node('small', item.name || item.container || typeLabel(item.type));
    if (!item.name) subtitle.className = 'mobile-type';
    else subtitle.title = item.name;
    title.append(subtitle);
    button.append(fileIcon(item.type, item.container), title);
    button.setAttribute('aria-label', 'Inspect base ID ' + item.id);
    cell.append(button);
    const file = node('td', item.file);
    if (item.aliases) {
        const aliases = node('span', '+' + item.aliases, 'aliases');
        aliases.title = 'Select this row to see all file IDs';
        file.append(aliases);
    }
    row.append(cell, file, node('td', item.type ? typeLabel(item.type) : '—', 'type'),
        node('td', item.container || '—', 'container-column'), node('td', size(item.size)));
    row.onclick = () => select(row, item);
    return row;
}

async function load(page) {
    if (!archive) return;
    clearTimeout(searchTimer);
    listing?.abort();
    preview?.abort();
    selected = null;
    listing = new AbortController();
    const {signal} = listing;
    state.page = page;
    const query = new URLSearchParams({...state, q: $('query').value.trim(), container: $('container').value});
    $('scroll').setAttribute('aria-busy', 'true');
    try {
        const result = await (await request('api/files?' + query, signal)).json();
        if (signal.aborted) return;
        status(true);
        const {items, total, pageSize} = result;
        $('total').textContent = format(total);
        $('rows').replaceChildren(...items.map(fileRow));
        if ($('drawer').contains($('inspector'))) $('drawer').close();
        $('scroll').scrollTop = 0;
        $('notice').hidden = !!total;
        $('pages').hidden = !total;
        $('range').textContent = total ? format((page - 1) * pageSize + 1) + '–' +
            format(Math.min(page * pageSize, total)) + ' of ' + format(total) : '0 files';
        pageCount = Math.ceil(total / pageSize);
        $('page').value = page;
        $('max-page').textContent = 'of ' + format(pageCount);
        $('prev').disabled = $('first').disabled = page <= 1;
        $('next').disabled = $('last').disabled = page >= pageCount;
        document.querySelectorAll('[data-sort]').forEach(button => {
            button.querySelector('svg')?.remove();
            button.parentElement.removeAttribute('aria-sort');
            if (button.dataset.sort === state.sort) {
                button.append(icon(state.order === 'asc' ? 'arrow-up' : 'arrow-down'));
                button.parentElement.setAttribute('aria-sort', state.order === 'asc' ? 'ascending' : 'descending');
            }
        });
        $('detail').replaceChildren(node('p', 'Select a file to see its details.', 'message'));
        if (!total) message('No files match these filters.', 'Clear filters', resetFilters);
        else if (desktop.matches && !$('inspector').hidden) select($('rows').firstChild, items[0]);
    } catch (error) {
        if (signal.aborted) return;
        status(false);
        $('rows').replaceChildren();
        $('detail').replaceChildren();
        $('pages').hidden = true;
        $('range').textContent = $('total').textContent = '';
        message('Could not load files. Check the server connection.', 'Retry', () => load(page));
    } finally {
        if (!signal.aborted) $('scroll').setAttribute('aria-busy', 'false');
    }
}

$('query').oninput = () => {
    clearTimeout(searchTimer);
    searchTimer = setTimeout(() => load(1), 220);
};
$('query').onkeydown = event => { if (event.key === 'Enter') load(1); };
$('container').onchange = () => load(1);
document.querySelectorAll('[data-sort]').forEach(button => {
    button.onclick = () => {
        state.order = state.sort === button.dataset.sort && state.order === 'asc' ? 'desc' : 'asc';
        state.sort = button.dataset.sort;
        load(1);
    };
});
$('first').onclick = () => load(1);
$('last').onclick = () => load(pageCount);
$('next').onclick = () => load(Math.min(pageCount, state.page + 1));
$('prev').onclick = () => load(Math.max(1, state.page - 1));
$('page').onfocus = () => $('page').select();
$('page').onkeydown = event => { if (event.key === 'Enter') $('page').blur(); };
$('page').onchange = () => {
    const page = Number($('page').value);
    if (Number.isInteger(page) && page > 0 && page <= pageCount) load(page);
    else $('page').value = state.page;
};
document.addEventListener('keydown', event => {
    if (event.defaultPrevented || event.target.matches('input, select, audio') ||
        document.querySelector('dialog[open]') || event.ctrlKey || event.metaKey) return;
    if (event.key === '/') {
        event.preventDefault();
        $('query').focus();
    }
    if (!desktop.matches || !['ArrowUp', 'ArrowDown'].includes(event.key)) return;
    const current = $('rows').querySelector('.selected');
    const next = event.key === 'ArrowUp' ? current?.previousElementSibling : current?.nextElementSibling;
    if (next) {
        event.preventDefault();
        next.click();
        next.querySelector('button').focus({preventScroll: true});
        next.scrollIntoView({block: 'nearest'});
    }
});

function hexPreview(bytes) {
    const pre = node('pre', null, 'hex');
    const hex = n => n.toString(16).padStart(2, '0').toUpperCase();
    for (let i = 0; i < bytes.length; i += 8) {
        const row = bytes.slice(i, i + 8).map(hex);
        pre.append(node('span', hex(i).padStart(4, '0')), '   ' + row.join(' ') + '\n');
    }
    return pre;
}

function stringPreview(panel, id, signal) {
    const section = node('section', null, 'strings');
    const summary = node('small');
    const search = node('input', null, 'form-control');
    search.type = 'search';
    search.maxLength = 120;
    search.placeholder = 'Find text or record number';
    search.setAttribute('aria-label', 'Find in STRS');
    const params = new URLSearchParams(location.search);
    if (params.get('base') === String(id) && /^\d{1,6}$/.test(params.get('slot')))
        search.value = params.get('slot');
    const all = node('input');
    all.type = 'checkbox';
    const label = node('label');
    label.append(all, 'Include locked and empty records');
    const records = node('div', null, 'records');
    const pages = node('div', null, 'preview-tools');
    const count = node('span');
    count.setAttribute('aria-live', 'polite');
    const prev = stepButton('left', 'Previous strings');
    const next = stepButton('right', 'Next strings');
    pages.append(prev, count, next);
    pages.hidden = true;
    section.append(summary, search, label, records, pages);
    panel.append(node('h2', 'STRS string table'), section);

    let page = 1, pending, timer;
    function cancel() {
        clearTimeout(timer);
        pending?.abort();
    }
    signal.addEventListener('abort', cancel, {once: true});
    async function read(number) {
        cancel();
        pending = new AbortController();
        const current = pending.signal;
        const query = new URLSearchParams({id, page: number, q: search.value.trim(), readable: all.checked ? 0 : 1});
        try {
            const result = await (await request('api/strings?' + query, current)).json();
            if (current.aborted) return;
            const {items, total, pageSize, locked, empty} = result;
            page = number;
            const readable = result.count - locked - empty;
            summary.textContent = format(readable) + ' readable · ' + format(locked) + ' locked · ' + format(empty) + ' empty';
            label.hidden = !locked && !empty;
            records.replaceChildren();
            records.scrollTop = 0;
            for (const record of items) {
                const row = node('div');
                const text = node('span', record.locked ? 'Locked' : record.text || 'Empty');
                if (record.locked || !record.text) text.className = 'unavailable';
                row.append(node('small', '#' + record.index), text);
                row.title = record.length + ' bytes';
                records.append(row);
            }
            if (!total) {
                records.textContent = !result.count ? 'No complete records found.' :
                    !all.checked && !readable ? 'This table has no readable strings.' : 'No matching records.';
            }
            const first = (page - 1) * pageSize;
            count.textContent = format(first + 1) + '–' + format(first + items.length) + ' of ' + format(total);
            pages.hidden = total <= pageSize;
            prev.disabled = page === 1;
            next.disabled = first + pageSize >= total;
        } catch (error) {
            if (!current.aborted) {
                records.textContent = error.message;
                pages.hidden = true;
            }
        }
    }
    prev.onclick = () => read(page - 1);
    next.onclick = () => read(page + 1);
    all.onchange = () => read(1);
    search.oninput = () => {
        cancel();
        timer = setTimeout(() => read(1), 200);
    };
    read(1);
}

async function showDetail(item) {
    preview?.abort();
    preview = new AbortController();
    const {signal} = preview;
    const panel = $('detail');
    panel.scrollTop = 0;
    panel.replaceChildren(node('p', 'Reading file…', 'message'));
    try {
        const detail = await (await request('api/entry?id=' + item.id, signal)).json();
        if (signal.aborted) return;
        const identity = node('div', null, 'identity');
        const name = node('div', item.name || detail.filename);
        name.append(node('small', item.name ? detail.filename : typeLabel(detail.type)));
        const copy = node('button', null, 'btn icon');
        copy.title = 'Copy base ID';
        copy.setAttribute('aria-label', copy.title);
        copy.append(icon('copy'));
        copy.onclick = async () => {
            try {
                await navigator.clipboard.writeText(String(item.id));
                copy.replaceChildren(icon('check2'));
                setTimeout(() => copy.replaceChildren(icon('copy')), 1300);
            } catch {
                window.prompt('Copy base ID', item.id);
            }
        };
        identity.append(fileIcon(detail.type, detail.container), name, copy);
        const download = node('a', 'Download file', 'btn btn-primary download');
        download.prepend(icon('download'));
        download.href = 'api/download?id=' + item.id;
        download.download = detail.filename;
        panel.replaceChildren(identity, detail.downloadable ? download :
            node('p', 'This file exceeds the web download limit of 256 MiB.', 'message'));
        if (detail.container === 'MODL' && detail.downloadable) modelPreview(panel, item.id, signal);
        if (detail.container === 'PIMG' && detail.downloadable) pimgPreview(panel, item.id, signal);
        if (detail.clips || detail.sources) soundPreview(panel, item.id, detail, signal);
        if (detail.type === 'strs') stringPreview(panel, item.id, signal);
        if (detail.image || detail.type === 'texture' || detail.type === 'dds') {
            const frame = node('div', null, 'preview');
            panel.append(node('h2', 'Preview'), frame);
            if (detail.image) {
                const image = new Image();
                image.alt = detail.filename;
                image.onerror = () => frame.replaceChildren('Image preview unavailable');
                image.src = 'api/image?id=' + item.id;
                frame.append(image);
            } else texture(item, frame, signal);
        }
        const properties = node('dl');
        function field(title, value, hint) {
            const entry = node('dd', value);
            if (hint) entry.title = hint;
            properties.append(node('dt', title), entry);
        }
        field('Base ID', item.id);
        field(detail.files.length > 1 ? 'File IDs' : 'File ID', detail.files.join(', '));
        if (item.type && item.type !== detail.type) field('Indexed type', typeLabel(item.type));
        if (detail.container) field('Container', detail.container);
        field('Stored size', size(item.size), format(item.size) + ' bytes');
        field('Decoded size', size(detail.decoded), format(detail.decoded) + ' bytes');
        field('Compression', detail.compressed ? 'Method 0' : 'None');
        field('Offset', '0x' + detail.offset.toString(16).toUpperCase());
        panel.append(node('h2', 'Properties'), properties);
        if (detail.chunks.length) {
            const chunks = node('div', null, 'chunks');
            for (const chunk of detail.chunks) chunks.append(node('code', chunk));
            panel.append(node('h2', 'Chunks'), chunks);
        }
        if (detail.text) panel.append(node('h2', 'Text preview'), node('pre', detail.text));
        if (detail.bytes.length) {
            panel.append(node('h2', 'Hex · first ' + detail.bytes.length + ' bytes'), hexPreview(detail.bytes));
        }
    } catch (error) {
        if (!signal.aborted) panel.replaceChildren(node('p', error.message, 'message'));
    }
}

start();
