// Optional refresh from the repository root. No Node tools are needed to build Castlemist.
// npm install --prefix build/web-deps --no-save bootstrap@5.3.8 bootstrap-icons@1.13.1 sass@1.89.2
// node src/app/web/vendor/build.cjs
const fs = require('node:fs');
const path = require('node:path');
const modules = path.resolve('build/web-deps/node_modules');
const sass = require(path.join(modules, 'sass'));
const read = file => fs.readFileSync(path.join(modules, file), 'utf8').trim();
const write = (file, data) => fs.writeFileSync(path.join(__dirname, file), data + '\n');

const styles = sass.compileString(
    '$theme-colors: ("primary": #3879ec);' +
    '@import "functions", "variables", "variables-dark", "maps", "mixins", "root", "reboot",' +
    '"buttons", "forms/form-control", "forms/form-select", "tables", "spinners", "helpers/visually-hidden";',
    {loadPaths: [path.join(modules, 'bootstrap/scss')], style: 'compressed', logger: sass.Logger.silent}
);
write('bootstrap.min.css', '/*! Bootstrap 5.3.8\n' + read('bootstrap/LICENSE') + '\n*/\n' + styles.css);

const names = [
    'arrow-down', 'arrow-up', 'box', 'braces', 'check2', 'chevron-left', 'chevron-right',
    'chevron-double-left', 'chevron-double-right', 'copy', 'database', 'download', 'file-earmark',
    'file-earmark-binary', 'file-earmark-text', 'files', 'hdd', 'image', 'images',
    'layout-sidebar-inset-reverse', 'list', 'moon', 'music-note-beamed', 'search',
    'sliders', 'sun', 'tag', 'x-lg', 'box-seam', 'arrows-fullscreen', 'fullscreen-exit',
    'zoom-in', 'zoom-out', 'arrow-counterclockwise', 'play-fill', 'pause-fill'
];
const sprite = names.map(name => read('bootstrap-icons/icons/' + name + '.svg')
    .replace(/^<svg[^>]+>/, '<symbol id="' + name + '" viewBox="0 0 16 16">')
    .replace('</svg>', '</symbol>')).join('\n');
write('icons.svg', '<!-- Bootstrap Icons 1.13.1\n' + read('bootstrap-icons/LICENSE') +
    '\n-->\n<svg xmlns="http://www.w3.org/2000/svg">\n' + sprite + '\n</svg>');
