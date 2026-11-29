import fs from 'node:fs';
const labels = {874:'windows-874',932:'shift_jis',936:'gbk',949:'euc-kr',950:'big5',
  1250:'windows-1250',1251:'windows-1251',1252:'windows-1252',1253:'windows-1253',1254:'windows-1254',
  1255:'windows-1255',1256:'windows-1256',1257:'windows-1257',1258:'windows-1258'};
const cps = s => [...s].map(c => c.codePointAt(0).toString(16).toUpperCase().padStart(4,'0')).join(' ');
const out = [];
for (const [p, label] of Object.entries(labels)) {
  const td = new TextDecoder(label);
  const lines = fs.readFileSync(`dump/dec${p}.tsv`, 'utf8').split('\n').filter(Boolean);
  let single = 0, pair = 0, sd = 0, pd = 0, nets = {};
  const ex = [];
  for (const ln of lines) {
    const [hex, net] = ln.replace(/\r$/, '').split('\t');
    const bytes = Uint8Array.from(hex.match(/../g).map(h => parseInt(h, 16)));
    const js = cps(td.decode(bytes));
    const isPair = bytes.length === 2;
    if (isPair) pair++; else single++;
    if (js !== net) {
      if (isPair) pd++; else sd++;
      const cat = (net === 'FFFD' || net.startsWith('FFFD')) ? 'net=FFFD' : (js.includes('FFFD') ? 'js=FFFD(net maps)' : 'both-map-differently');
      nets[cat] = (nets[cat] || 0) + 1;
      if (ex.length < 6 && !(isPair && ex.filter(e=>e.pair).length>=3)) ex.push({hex, net, js, pair: isPair});
    }
  }
  out.push(`cp${p} (${label}): single ${sd}/${single} differ; pairs ${pd}/${pair} differ; kinds ${JSON.stringify(nets)}`);
  for (const e of ex) out.push(`    ${e.hex}  .NET=${e.net}  WHATWG=${e.js}`);
}
console.log(out.join('\n'));
