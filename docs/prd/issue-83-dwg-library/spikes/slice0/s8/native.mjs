// Which of the 41 pages do WHATWG TextDecoder/TextEncoder (Node == browsers) support, and with what quirks?
const labels = {
  874: 'windows-874', 932: 'shift_jis', 936: 'gbk', 949: 'euc-kr', 950: 'big5',
  1250: 'windows-1250', 1251: 'windows-1251', 1252: 'windows-1252', 1253: 'windows-1253', 1254: 'windows-1254',
  1255: 'windows-1255', 1256: 'windows-1256', 1257: 'windows-1257', 1258: 'windows-1258',
  437: 'ibm437', 720: 'ibm720', 737: 'ibm737', 775: 'ibm775', 850: 'ibm850', 852: 'ibm852', 855: 'ibm855',
  857: 'ibm857', 860: 'ibm860', 861: 'ibm861', 863: 'ibm863', 864: 'ibm864', 865: 'ibm865', 866: 'ibm866',
  869: 'ibm869', 28591: 'iso-8859-1', 28592: 'iso-8859-2', 28593: 'iso-8859-3', 28594: 'iso-8859-4',
  28595: 'iso-8859-5', 28596: 'iso-8859-6', 28597: 'iso-8859-7', 28598: 'iso-8859-8', 28599: 'iso-8859-9',
  28603: 'iso-8859-13', 28605: 'iso-8859-15', 1361: 'johab' };
const ok = [], missing = [], aliased = [];
for (const [cp, l] of Object.entries(labels)) {
  try {
    const d = new TextDecoder(l);
    ok.push(cp);
    if (d.encoding !== l) aliased.push(`${cp}:${l}->${d.encoding}`);
  } catch { missing.push(cp); }
}
console.log('TextDecoder supports', ok.length, 'of', Object.keys(labels).length);
console.log('missing:', missing.join(' '));
console.log('aliased to another encoding:', aliased.join(', '));
console.log('iso-8859-1 decode of 0x80 = U+' + new TextDecoder('iso-8859-1').decode(new Uint8Array([0x80])).codePointAt(0).toString(16).toUpperCase() + ' (.NET 28591 gives U+0080)');
const te = new TextEncoder();
console.log('TextEncoder.encoding =', te.encoding, '(the constructor takes no label: UTF-8 only)');
