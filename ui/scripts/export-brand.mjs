import { Resvg } from '@resvg/resvg-js';
import { existsSync, readFileSync, writeFileSync } from 'node:fs';
import { fileURLToPath } from 'node:url';
import { resolve } from 'node:path';

const root = fileURLToPath(new URL('../../', import.meta.url));
const master = readFileSync(resolve(root, 'resources/logo.svg'), 'utf8').replaceAll('\r\n', '\n');
const check = process.argv.includes('--check');
const sizes = [16, 20, 24, 28, 30, 32, 40, 48, 64, 96, 128, 256];
function output(name, data) {
  const file = resolve(root, name);
  const actual = existsSync(file) ? readFileSync(file) : Buffer.alloc(0);
  const valid = typeof data === 'string' ? actual.toString().replaceAll('\r\n', '\n') === data : actual.equals(data);
  if (valid) return;
  if (check) throw new Error('Outdated brand asset ' + name);
  writeFileSync(file, data);
}
function render(svg, size) {
  return new Resvg(svg, {font: {loadSystemFonts: false}, fitTo: {mode: 'width', value: size}}).render();
}

// Small tray frames use BGRA DIBs with a bottom-up AND mask for GDI.
function dib(frame, n) {
  const stride = Math.ceil(n / 32) * 4;
  const mask = 40 + n * n * 4;
  const result = Buffer.alloc(mask + n * stride);
  [40, n, 2*n, 0x200001, 0, n*n*4].forEach((v,i) => result.writeUInt32LE(v, i*4));
  const pixels = frame.pixels;
  for (let y = 0; y < n; y++) for (let x = 0; x < n; x++) {
    const src = ((n-1-y)*n + x)*4;
    const dest = 40 + (y*n + x)*4;
    const alpha = pixels[src+3];
    if (!alpha) {
      result[mask + y*stride + (x >> 3)] |= 128 >> (x % 8);
      continue;
    }
    for (let c = 0; c < 3; c++)
      result[dest+c] = Math.min(255, Math.round(pixels[src+2-c]*255/alpha));
    result[dest+3] = alpha;
  }
  return result;
}
function ico(svg) {
  const index = Buffer.alloc(6+16*sizes.length);
  index.writeUInt16LE(1, 2);
  index.writeUInt16LE(sizes.length, 4);
  let offset = index.length;
  const frames = sizes.map((size,i) => {
    const frame = render(svg,size);
    const bytes = size < 64 ? dib(frame,size) : frame.asPng();
    const entry = 6 + i*16;
    index[entry] = index[entry+1] = size % 256;
    index.writeUInt16LE(1,entry+4);
    index.writeUInt16LE(32,entry+6);
    index.writeUInt32LE(bytes.length,entry+8);
    index.writeUInt32LE(offset,entry+12);
    offset += bytes.length;
    return bytes;
  });
  return Buffer.concat([index, ...frames]);
}
const wrench = master.match(/<path transform="[^"]+"[^>]* d="([^"]+)"/)?.[1];
const bars = master.match(/<rect x="[^>]+\/>/g);
if (!wrench || bars?.length !== 4) throw new Error('Review updated Tools master geometry');
const monochrome = fill => '<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 100 100" width="100" height="100">' +
  '<g transform="translate(-35 -32) scale(1.5)">' + bars.join('').replaceAll('#F4F6F8',fill) + '</g>' +
  '<path fill="'+fill+'" fill-rule="evenodd" transform="translate(79 78) scale(1.32) translate(-79 -82)" d="'+wrench+'"/></svg>\n';
const white = monochrome('#FFFFFF');
const black = monochrome('#14181C');
for (const folder of ['resources','ui/public']) {
  for (const [color,svg] of Object.entries({white,black,color:master}))
    output(folder+'/t-ribbon-'+color+'.svg',svg);
}
for (const [name,data] of Object.entries({'logo':master,'favicon':master,'logo-small':white,'logo-dark':black,'logo-white':white}))
  output('ui/public/'+name+'.svg',data);
const color = ico(master);
for (const name of ['resources/app','resources/tray_color','ui/public/app','ui/public/favicon','ui/public/tray_color'])
  output(name+'.ico',color);
output('resources/tray.ico',ico(white));
output('resources/tray_dark.ico',ico(black));
for (const [name,size] of Object.entries({'resources/app_icon_hires':1024,'ui/public/Logo':1024,
  'ui/public/logo_active':256,'ui/public/favicon-48':48})) output(name+'.png',render(master,size).asPng());
output('ui/src/components/wrench.generated.ts', '// Generated from resources/logo.svg by export-brand.mjs\nexport const wrenchPath = '+JSON.stringify(wrench)+';\n');
console.log('EisbarTools SVG, PNG, ICO (12 sizes) ' + (check ? 'verified' : 'generated'));
