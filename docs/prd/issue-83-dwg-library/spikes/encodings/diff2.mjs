import fs from 'node:fs';
const labels = {932:'shift_jis',936:'gbk',949:'euc-kr',950:'big5'};
const cps = s => [...s].map(c => c.codePointAt(0).toString(16).toUpperCase().padStart(4,'0')).join(' ');
const out = [];
for (const [p, label] of Object.entries(labels)) {
  const td = new TextDecoder(label);
  const lines = fs.readFileSync(`dump/dec${p}.tsv`, 'utf8').split(/\r?\n/).filter(Boolean);
  const cat = {}; const ex = {};
  let netValid = 0, netInvalidish = 0, jsValid = 0;
  for (const ln of lines) {
    const [hex, net] = ln.split('\t');
    if (hex.length !== 4) continue;
    const bytes = Uint8Array.from(hex.match(/../g).map(h => parseInt(h, 16)));
    const js = cps(td.decode(bytes));
    const n = net.split(' ');
    // .NET "valid" = single code point that is not ?, 30FB(932 default), PUA, nor trail-passthrough sequences
    const netBad = n.length !== 1 || net === '003F' || net === '30FB' || /^(E[0-9A-F]{3}|F[0-8][0-9A-F]{2})$/.test(net);
    const jsBad = js.includes('FFFD') || js.split(' ').length !== 1;
    if (!netBad) netValid++; else netInvalidish++;
    if (!jsBad) jsValid++;
    let k;
    if (js === net) k = 'same';
    else if (!netBad && !jsBad) k = 'both-valid-different';
    else if (!netBad && jsBad) k = 'net-valid_js-invalid';
    else if (netBad && !jsBad) k = 'net-invalid_js-valid';
    else k = 'both-invalid-different-form';
    cat[k] = (cat[k] || 0) + 1;
    (ex[k] ||= []).length < 5 && ex[k].push(`${hex} .NET=${net} WHATWG=${js}`);
  }
  out.push(`cp${p}/${label}: .NET valid mappings=${netValid}, WHATWG valid=${jsValid}; ${JSON.stringify(cat)}`);
  for (const [k, v] of Object.entries(ex)) if (k !== 'same') out.push(`  ${k}: ` + v.join(' | '));
}
console.log(out.join('\n'));
