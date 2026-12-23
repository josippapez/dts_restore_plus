from pathlib import Path
import subprocess,tempfile
f=(Path(__file__).resolve().parents[2] / 'init_dts25.sh').read_text()
fn=f[f.index('w25_cmv40_ready() ('):f.index('# Is the live media registry one WE wrote?')]
with tempfile.TemporaryDirectory() as t:
 p=Path(t); parser=p/'libgstvideoparsersbad.so'; helper=p/'libnative_cmv40.so'; marker=p/'cmv40.sha256'; live=p/'live'
 parser.write_bytes(b'parser');helper.write_bytes(b'helper');live.write_bytes(b'parser')
 marker.write_bytes(subprocess.check_output(['sha256sum',parser.name,helper.name],cwd=p))
 common=f'''VERDICT=verified
M_LIBAV=b6bd548d7ce362613fff6674a4556b85
M_ISOMP4=fc669a9c2b03581fcb2f88654129989d
M_MPEGTS=45eade4fe51301b9b736fe6789669018
MYPARSE={parser}
LGPARSE={live}
MYLIBS={p}
LD_SO=/bin/true
w25_product_id() {{ echo OLED65C26LD; }}
sha256sum() {{ if [ "$1" = /usr/lib/librpu_m.so ]; then echo '0b9a2d14c354a4219eac35520270b7713bf1450e402adaa1007c60e0737cf39a  /usr/lib/librpu_m.so'; else command sha256sum "$@"; fi; }}
stat() {{ printf '0:'; command stat -c %a "$3"; }}
'''
 def run(s='',ok=True):
  rc=subprocess.run(['sh','-c',common+fn+s+'\nw25_cmv40_ready']).returncode
  assert (rc==0)==ok, (s,rc)
 run();run('FEL_ON=1',False);run('FEL_ON=0');run('VERDICT=forced',False);run('M_LIBAV=wrong',False);run('w25_product_id() { echo OLED65G36LA; }',False)
 helper.write_bytes(b'changed');run(ok=False);helper.write_bytes(b'helper');live.write_bytes(b'wrong');run(ok=False);live.write_bytes(b'parser');marker.unlink();run(ok=False)
 print('PASS: verified pair, FEL isolation, forced profile refusal, fingerprint mismatch, unsupported model, helper drift, live parser drift, absent manifest')
