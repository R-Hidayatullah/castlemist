'use strict';

const params = new URLSearchParams(location.search);
const page = $('page');
const query = $('query');
const scope = $('scope');
const controller = new AbortController();
const signal = controller.signal;
const categories = new Map();
const collections = [
    ['World of Tyria', ['c11','c60','c45','c63','c52','c59','c82']],
    ['Equipment & items', ['c35','c66','c12','c14','c54','c8','c30']],
    ['Characters & combat', ['c386','c64','c77','c67','c10','c81','c56']],
    ['Story & progression', ['c68','c57','c0','c1','c73','c74','c75','c62']],
    ['Appearance & travel', ['c51','c9','c23','c302','c48','c38','c44','c55','c410','c42']],
    ['Guilds', ['c24','c25','c27']],
    ['Archive & media', ['text','images','audio','models','atlases','groups']]
];

function link(title, href, style) {
    const a = node('a', title, style);
    a.href = href;
    return a;
}
function wiki(title, values, style) {
    return link(title, 'wiki?' + new URLSearchParams(values), style);
}
function label(id) {
    return categories.get(id)?.label || 'File';
}
function plural(id) {
    const name = label(id);
    if (id === 'c52') return 'Points of Interest';
    if (id === 'c302') return 'Mount Skins';
    if (id === 'c67' || !id.startsWith('c')) return name;
    return name.endsWith('y') ? name.slice(0,-1) + 'ies' : name + 's';
}
function section(title) {
    const box = node('section');
    box.append(node('h2', title));
    return box;
}
function category(id, singular = false) {
    return wiki(singular ? label(id) : plural(id), {category: id});
}
function entry(item, style) {
    if (item.entry != null) return wiki(item.title, {entry: item.entry}, style);
    if (item.asset) return wiki(item.title, {asset: item.asset}, style);
    if (item.group) return wiki(item.title, {group: item.group}, style);
    return node('span', item.title, style);
}
function clean(value) {
    // Render game markup as plain text. Never interpret DAT strings as HTML.
    return value.replace(/<br\s*\/?>/gi, '\n').replace(/<\/?c(?:=[^>]*)?>/gi, '').trim();
}
function image(base, title, type = '') {
    const frame = node('span', null, 'picture');
    if (type && type !== 'texture' && type !== 'dds') {
        const img = node('img');
        img.src = 'api/image?id=' + base;
        img.alt = title;
        img.loading = 'lazy';
        frame.append(img);
    } else {
        // Only decode textures as they enter the viewport.
        frame.dataset.base = base;
        previews.observe(frame);
    }
    return frame;
}
const previews = new IntersectionObserver(entries => {
    for (const item of entries) {
        if (!item.isIntersecting) continue;
        const frame = item.target;
        previews.unobserve(frame);
        texture({id: frame.dataset.base}, frame, signal);
    }
}, {rootMargin: '100px'});

function navigation(summary) {
    const current = params.get('category') || '';
    for (const cat of summary.categories) categories.set(cat.id, cat);
    const media = ['images','audio','models','atlases'];
    for (const cat of [...categories.values()].sort((a,b) => a.label.localeCompare(b.label))) {
        if (!params.has('group') || media.includes(cat.id)) scope.add(new Option(plural(cat.id), cat.id));
    }
    scope.value = current;
    for (const [title, ids] of [
        ['Game guide', ['c45','c52','c35','c66','c64','c77','c67','c68','c0']],
        ['Archive', ['text',...media,'groups']]
    ]) {
        const links = ids.filter(id => categories.has(id));
        if (!links.length) continue;
        $('quick').append(node('h3', title));
        for (const id of links) {
            const a = category(id);
            if (id === current) a.setAttribute('aria-current','page');
            $('quick').append(a);
        }
    }
    if (!location.search) $('home').setAttribute('aria-current','page');
    const sources = $('sources');
    sources.append(node('h3', 'Data sources'), node('strong', 'Gw2.dat'));
    if (summary.local) sources.append(node('span', summary.local), node('small','Build ' + summary.build));
    if (summary.supplement) sources.append(node('small',format(summary.supplemented) + ' names from index'));
    sources.append(node('small','Offline · Read only'));
    if (summary.warning) page.append(node('p', summary.warning, 'notice'));
    if (!summary.indexed && !location.search)
        page.append(node('p','Build an index in Castlemist to browse all supported media by type. Linked files can be opened directly.', 'notice'));
}

function home(data) {
    const {summary,featured} = data;
    const hero = node('div', null, 'hero');
    hero.append(node('div', 'Offline edition', 'eyebrow'), node('h1','Guild Wars 2 Wiki'));
    const n = summary.records;
    hero.append(node('p', format(n) + ' game records  ·  ' + format(categories.get('text')?.count || 0) + ' readable texts'));
    page.append(hero);
    const directory = node('div', null, 'directory');
    directory.id = 'categories';
    const extras = node('div');
    for (const [title, ids] of collections) {
        const items = ids.filter(id => categories.has(id));
        if (!items.length) continue;
        const box = section(title);
        for (const id of items) {
            const a = category(id);
            a.append(node('small', format(categories.get(id).count)));
            box.append(a);
        }
        (title === 'Guilds' || title === 'Archive & media' ? extras : directory).append(box);
    }
    if (extras.childElementCount) directory.append(extras);
    if (featured.length) {
        const spotlight = section('From the archive');
        const cards = node('div', null, 'spotlight');
        for (const item of featured) {
            const a = entry(item);
            a.replaceChildren(image(item.icon, item.title));
            const text = node('div');
            text.append(node('small',label(item.category)),node('strong', item.title),node('span',clean(item.description)));
            a.append(text);
            cards.append(a);
        }
        spotlight.append(cards);
        page.append(spotlight);
    }
    if (directory.childElementCount) page.append(directory);
    if (!n) page.append(node('p','No supported game records were found. Open a full Gw2.dat for the game guide. You can still search file and base IDs here.', 'notice'));
    const help = node('p',null,'help');
    help.append('Search by name, game text, chat link or ID. Use ',node('code','file:101'),', ',node('code','base:5'),' or ',node('code','asset:333'),' for a specific ID type.');
    page.append(help);
}

function breadcrumbs(...parts) {
    const trail = node('div',null,'trail');
    trail.append(link('Main page','wiki'));
    for (const part of parts) trail.append('  /  ',part);
    page.append(trail);
}
function heading(text) {
    document.title = text + ' · Castlemist Wiki';
    page.append(node('h1',text));
}
function pagination(data) {
    const last = Math.ceil(data.total / data.pageSize);
    if (last <= 1 && data.page === 1) return;
    const nav = node('div',null,'pages');
    function add(text, number) {
        const q = new URLSearchParams(params);
        q.set('page',number);
        nav.append(wiki(text,q));
    }
    if (data.page > 1) { add('First',1); add('Previous',data.page - 1); }
    nav.append(node('span','Page ' + format(data.page) + ' of ' + format(last)));
    if (data.page < last) { add('Next',data.page + 1); add('Last',last); }
    page.append(nav);
}
function results(data) {
    const group = data.group;
    const title = group?.title || (query.value ? 'Search results' : plural(scope.value));
    breadcrumbs(group ? category('groups') : 'Browse');
    heading(title);
    if (group && !group.available) {
        page.append(node('p','This manifest is unavailable or incomplete in Local.dat.'));
        return;
    }
    const detail = node('p',format(data.total) + (data.total === 1 ? ' result' : ' results'), 'count');
    if (query.value) detail.append(' for “' + query.value + '”');
    if (scope.value && (query.value || group)) detail.append(' in ',category(scope.value));
    if (group) detail.append(' · ',link('Search the entire wiki','wiki'));
    page.append(detail);
    if (!data.total) page.append(node('p','Try fewer words, another category or a numeric ID.'));
    pagination(data);
    const grid = node('div',null,'results');
    for (const item of data.items) {
        const row = node('div',null,'result');
        const body = node('div');
        if (item.category === 'text') {
            body.append(node('p',clean(item.title)),link((item.textId ? 'Text ' + item.textId + ' · ' : '') +
                'Table ' + item.table + ' · Slot ' + item.slot,'./?base=' + item.table + '&slot=' + item.slot,'meta'));
        } else {
            const a = entry(item);
            if (item.icon || item.category === 'images') {
                const thumb = entry(item,'thumb');
                thumb.setAttribute('aria-label',item.title);
                thumb.replaceChildren(image(item.icon || item.asset,item.title,item.type));
                row.append(thumb);
            }
            body.append(a);
            const meta = [label(item.category)];
            if (item.id) meta.push('ID ' + item.id);
            if (item.group) meta.push(item.available ? format(item.count) + ' files' : 'Unavailable');
            if (item.file) meta.push('File ' + item.file);
            if (item.logical) meta.push('Asset ' + item.logical, item.source);
            if (item.container) meta.push(item.container);
            body.append(node('small',meta.join(' · '),'meta'));
            if (item.description) body.append(node('span',clean(item.description),'snippet'));
        }
        row.append(body);
        grid.append(row);
    }
    page.append(grid);
    pagination(data);
}

function related(title, items) {
    if (!items?.length) return;
    const box = section(title);
    const links = node('div',null,'related');
    for (const item of items) {
        const a = entry(item);
        a.append(node('small',item.logical ? 'Asset ' + item.logical : label(item.category)));
        links.append(a);
    }
    box.append(links);
    page.append(box);
}
function assetLink(asset) {
    return link('Inspect in file browser','./?base=' + asset);
}
// Only add an area when a single polygon contains the marker and a single
// DAT sector on this map has the matching name.
function sectorFor(point, overlay, places) {
    const ctx = node('canvas').getContext('2d');
    const sectors = overlay.marks.filter(mark => {
        if (mark.map !== point.map || overlay.styles[mark.kind].kind !== 'sector' || mark.bounds.length < 3)
            return false;
        const path = new Path2D();
        for (const [x,y] of mark.bounds) path.lineTo(x,y);
        path.closePath();
        return ctx.isPointInPath(path,point.x,point.y);
    });
    if (sectors.length !== 1) return;
    const matches = places.filter(p => p.category === 'c63' && p.title === sectors[0].name);
    if (matches.length === 1) return matches[0];
}
async function locationMap(body, map, item, field) {
    const panel = node('div',null,'location');
    body.append(panel);
    const place = ['c52','c63'].includes(item.category) ? item.title : '';
    for (const world of [1,2]) {
        const view = await pimgPreview(panel,world,signal,true,{map,place,inline:true});
        if (view) {
            if (item.category === 'c52' && view.place) {
                const area = sectorFor(view.place,view.overlay,item.places);
                if (area) field('Area',entry(area));
            }
            panel.append(link('Open full map','./?world=' + world + '&map=' + map,'map'));
            return;
        }
    }
    panel.replaceChildren(node('small','No map tiles are available for this location.'));
}
async function preview(item, target) {
    try {
        const detail = await (await request('api/entry?id=' + item.asset, signal)).json();
        if (detail.image || ['texture','dds'].includes(detail.type)) {
            target.append(image(item.asset,item.title,detail.type));
        } else if (detail.clips || detail.sources) {
            soundPreview(target,item.asset,detail,signal);
        } else if (detail.text) target.append(node('pre',detail.text));
        else if (detail.container === 'MODL') target.append(node('p','Open the file browser to rotate the model and play animations.'));
        else if (detail.container === 'PIMG') target.append(node('p','Open the file browser to explore the atlas layers.'));
        target.append(assetLink(item.asset));
    } catch (e) {
        target.append(node('p', e.message),assetLink(item.asset));
    }
}
function article(item) {
    breadcrumbs(categories.has(item.category) ? category(item.category) : 'Files');
    heading(item.title);
    const info = node('div',null,'info');
    info.append(node('h2',label(item.category)));
    if (item.icon) {
        const a = wiki('',{asset:item.icon});
        a.setAttribute('aria-label','View icon');
        a.append(image(item.icon,item.title));
        info.append(a);
    }
    const fields = node('dl');
    function field(name, value) {
        if (!value) return;
        const d = node('dd');
        d.append(value);
        fields.append(node('dt',name),d);
    }
    const body = node('div',null,'article');
    if (item.asset) {
        field('Base ID',item.asset);
        field('File ID',item.file);
        field('Format',item.container || item.type);
        preview(item,body);
    } else {
        const map = item.links.find(r => r.category === 'c45');
        if (map) field('Map',entry(map));
        field('Game link',item.chat ? node('code',item.chat) : '');
        field('Data ID',item.dataId);
        field('UID',item.uid);
        field('Name text',item.nameId ? wiki(item.nameId,{q:item.nameId,category:'text'}) : '');
        field('Source',wiki('Pack ' + item.pack,{q:'file:' + item.pack}));
        if (item.supplemented) field('Name source','Index supplement');
        const lead = node('p');
        lead.append(node('strong',item.title), ' · ', category(item.category,true));
        if (map) lead.append(' in ',entry(map));
        body.append(lead);
        if (item.description) body.append(node('p',clean(item.description),'description'));
        if (item.note) body.append(node('blockquote',clean(item.note)));
        const mapId = item.category === 'c45' ? item.dataId : map?.id;
        if (mapId) locationMap(body,mapId,item,field);
        if (item.title.length >= 3) body.append(wiki('Find mentions in game text',{category:'text',q:item.title},'mentions'));
    }
    info.append(fields);
    const intro = node('div',null,'intro');
    intro.append(body,info);
    page.append(intro);
    related('Related entries',item.links?.filter(r => r.category !== 'c45' || !item.places?.length));
    if (item.places?.length) {
        const map = item.links.find(r => r.category === 'c45');
        const box = section('Other locations in ' + map.title);
        for (const id of ['c63','c52']) {
            const places = item.places.filter(r => r.category === id);
            if (!places.length) continue;
            const line = node('div',null,'locations');
            line.append(node('strong',plural(id)));
            for (const place of places) line.append(entry(place));
            box.append(line);
        }
        page.append(box);
    }
    related('Referenced by',item.incoming);
    related('Asset groups',item.groups);
    if (item.fileCount) {
        const box = section('Linked files');
        const gallery = node('div',null,'gallery');
        for (const file of item.assets) {
            const a = wiki('',{asset:file.asset});
            if (file.category === 'images') a.append(image(file.asset,file.title,file.type));
            else a.append(icon(file.category === 'audio' ? 'music-note-beamed' : 'file-earmark'));
            a.append(node('strong',label(file.category)),node('small','File ' + file.file));
            gallery.append(a);
        }
        const sound = item.assets.find(r => r.category === 'audio');
        if (sound) preview(sound,box);
        box.append(gallery);
        if (item.assets.length < item.fileCount)
            box.append(node('small',item.assets.length + ' available files shown out of ' + format(item.fileCount) + ' references.'));
        page.append(box);
    }
}

query.value = params.get('q') || '';
const narrow = matchMedia('(max-width: 575px)');
function searchHint() {
    const group = params.has('group');
    query.placeholder = narrow.matches ? (group ? 'Search group' : 'Search the wiki') :
        (group ? 'Search this group by name or ID' : 'Search names, game text or IDs');
    scope.options[0].text = narrow.matches ? 'All' : (group ? 'All group files' : 'All categories');
}
narrow.onchange = searchHint;
searchHint();
$('search').onsubmit = event => {
    event.preventDefault();
    const filter = new URLSearchParams();
    if (query.value.trim()) filter.set('q',query.value.trim());
    if (scope.value) filter.set('category',scope.value);
    if (params.has('group')) filter.set('group',params.get('group'));
    location.href = 'wiki?' + filter;
};
document.addEventListener('keydown', event => {
    if (event.key === '/' && !event.ctrlKey && !event.metaKey && !event.target.matches('input,select')) {
        event.preventDefault();
        query.focus();
    }
});
async function start() {
    try {
        let data;
        for (;;) {
            data = await (await request('api/wiki?' + params,signal)).json();
            if (!data.loading) break;
            $('loading').lastChild.textContent = data.loading + '…';
            await new Promise(resolve => setTimeout(resolve,500));
        }
        page.replaceChildren();
        navigation(data.summary);
        if (data.article) article(data.article);
        else if (data.items) results(data);
        else home(data);
        if (location.hash === '#categories') $('categories')?.scrollIntoView();
    } catch (e) {
        page.replaceChildren(node('h1','Wiki unavailable'),node('p',e.message),link('Main page','wiki'));
    }
}
start();
