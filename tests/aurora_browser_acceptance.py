#!/usr/bin/env python3
# SPDX-License-Identifier: LicenseRef-MITNC-1.0
"""Real XOS liteHTML browser: PS/2 navigation, hostile local input and teardown."""
import argparse,hashlib,json,re,sys,tempfile
from pathlib import Path
from unittest.mock import patch
ROOT=Path(__file__).resolve().parents[1];sys.path[:0]=[str(ROOT/'scripts'),str(ROOT/'tests')]
import boot_smoke
from boot_smoke import Guest
from task_smoke import send_bytes,pump
from process_smoke import command,resources
from graphics_guest import start_graphics, stop_graphics, reap_compositor, wait_for_scanout
from make_work_disk import create_fat32
from work_disk import transfer
p=argparse.ArgumentParser()
for n in ('image','payload','output'):p.add_argument('--'+n,type=Path,required=True)
p.add_argument('--case',choices=['interactive','negative','lifecycle'],default='interactive')
# Same backend switch as tests/virtio_gpu_acceptance.py: run the unchanged suites
# against real VirtIO-GPU2D with VBE disabled, or against the default VBE scanout.
p.add_argument('--backend',choices=['vbe','virtio'],default='vbe');a=p.parse_args();out=a.output.resolve();out.mkdir(parents=True,exist_ok=False)
sha=lambda p:hashlib.sha256(Path(p).read_bytes()).hexdigest();r=json.loads(a.payload.with_suffix('.receipt.json').read_text());assert sha(a.payload)==r['elf_sha256']
for n,h in r['inputs'].items():assert sha(n)==h,n
report={'status':'FAILED','case':a.case,'backend':a.backend,'image_sha256':sha(a.image),'elf_sha256':sha(a.payload),'receipt_sha256':sha(a.payload.with_suffix('.receipt.json')),'source_pages':{str(f.relative_to(ROOT)):sha(f) for f in (ROOT/'src/ports/aurora_browser/pages').iterdir()},'runner_sha256':sha(Path(__file__)),'checks':[]};g=None
pages=ROOT/'src/ports/aurora_browser/pages'
def mark(name,**kw):report['checks'].append({'name':name,'status':'PASSED',**kw});print(name,'PASSED',flush=True)
def key(k,d):g.qmp('input-send-event',{'events':[{'type':'key','data':{'down':d,'key':{'type':'qcode','data':k}}}]})
def stroke(k):key(k,True);key(k,False);pump(g,.025)
def chord(mod,k):key(mod,True);stroke(k);key(mod,False);pump(g,.05)
def type_text(text):
 codes={'/':'slash','.':'dot','-':'minus',' ':'spc'}
 for c in text:stroke(codes.get(c,c))
def navigate(path,expected=None):
 start=len(g.output);chord('ctrl','l');type_text(path);stroke('ret');g.expect(expected or b'BROWSER_LOADED path='+path.encode(),start=start,timeout=30);pump(g,.15);return start
def scroll_to_end():
 start=len(g.output);stroke('end')
 marker=b'BROWSER_SCROLL value='
 g.expect(marker,start=start,timeout=30)
 pos=g.output.index(marker,start)
 g.expect(b'\n',start=pos,timeout=30)
 line=bytes(g.output[pos:g.output.index(b'\n',pos)])
 return int(re.fullmatch(rb'BROWSER_SCROLL value=(\d+) max=\d+\r?',line)[1])
def click_xy(x,y):
 for _ in range(10):g.qmp('input-send-event',{'events':[{'type':'rel','data':{'axis':'x','value':-100}},{'type':'rel','data':{'axis':'y','value':-100}}]});pump(g,.025)
 for offset in range(0,max(x,y),80):g.qmp('input-send-event',{'events':[{'type':'rel','data':{'axis':'x','value':min(80,max(0,x-offset))}},{'type':'rel','data':{'axis':'y','value':min(80,max(0,y-offset))}}]});pump(g,.025)
 pump(g,.1)
 for down in (True,False):g.qmp('input-send-event',{'events':[{'type':'btn','data':{'button':'left','down':down}}]});pump(g,.1)
def screenshot(name, check=None):
 if check:
  im=wait_for_scanout(g,out/(name+'.ppm'),check)
  im.save(out/(name+'.png'));report.setdefault('screenshots',{})[name]=sha(out/(name+'.png'));return im
 g.qmp('screendump',{'filename':str(out/(name+'.ppm'))});from PIL import Image
 im=Image.open(out/(name+'.ppm'));assert im.size==(800,600);im.save(out/(name+'.png'));report.setdefault('screenshots',{})[name]=sha(out/(name+'.png'));return im
try:
 with tempfile.TemporaryDirectory(prefix='xos_browser_') as tmp:
  d=Path(tmp);disk=d/'work.img';create_fat32(disk,512);transfer(disk,'mkdir','/bin');transfer(disk,'mkdir','/web');transfer(disk,'import','/bin/aurora.elf',a.payload)
  for f in pages.iterdir():transfer(disk,'import','/web/'+f.name,f)
  malformed={'broken.html':b'<html><body><p>Unclosed','deep.html':b'<div>'*17+b'x'+b'</div>'*17,'huge.html':b'x'*32769,'script.html':b'<html><body><script>1</script></body></html>','attr.html':b'<html><body><p style\t="width:1e99px">x</p></body></html>','dimension.html':b'<html><body><img src="garden.bmp" width="9999999999"></body></html>','exponent.html':b'<html><head><style>body { width:1e9999px; }</style></head><body>x</body></html>','badexternal.css':b'body { width: 9999%; }','external.html':b'<html><head><link rel="stylesheet" href="badexternal.css"></head><body>x</body></html>','imports.html':b'<html><head>'+b'<link rel="stylesheet" href="theme.css">'*9+b'</head><body>x</body></html>','cycle.css':b'@import "cycle.css";','badcss.html':b'<html><head><style>@import "cycle.css";</style></head><body>test</body></html>','badimage.html':b'<html><body><h1>Bad image stays contained</h1><img src="bad.bmp"></body></html>','bad.bmp':b'BM'+b'\xff'*100}
  for name,data in malformed.items():f=d/name;f.write_bytes(data);transfer(disk,'import','/web/'+name,f)
  original=boot_smoke.qemu_command
  def guest_command(*args,**kw):
   cmd=original(*args,**kw)
   if a.backend=='virtio':cmd[cmd.index('-vga')+1]='none';cmd+=['-device','virtio-gpu-pci,id=vgpu,disable-legacy=on']
   return cmd
  with patch.object(boot_smoke,'qemu_command',guest_command):g=Guest(a.image.resolve(),str(out.relative_to(ROOT/'build'))+'/guest',work_disk=disk)
  report['qemu_command']=g.command;g.expect(b'xos64> ',timeout=45)
  if a.backend=='virtio':assert b'[display] backend=virtio-gpu-2d' in bytes(g.output) and b'backend=vbe fallback=1' not in bytes(g.output),'virtio backend not selected'
  send_bytes(g,b'run\r');g.expect_supervisor(trace=True);pump(g,1.2);base=resources(g);service, compositor = start_graphics(g);with_service=resources(g);report['baseline']=base;report['with_service']=with_service
  def start(background=False):
   b=len(g.output);send_bytes(g,(b'interactium-run --background' if background else b'interactium-run')+b' /bin/aurora.elf\r');g.expect(b'BROWSER_READY',start=b,timeout=90);pump(g,.3);return b
  def finish(b):
   stroke('esc');g.expect(b'kind=exited code=0',start=b,timeout=30);g.expect_supervisor(start=b);assert resources(g)==with_service
  b=start()
  assert b'BROWSER_LOADED path=/web/start.html' in bytes(g.output)[b:]
  assert b'BROWSER_CSS_LOADED path=/web/theme.css' in bytes(g.output)[b:]
  im=wait_for_scanout(g,out/'start.ppm',lambda pic: pic.size==(800,600) and sum(
   count for count,color in pic.getcolors(800*600) if color==(244,247,252))>50000)
  im.save(out/'start.png')
  report.setdefault('screenshots',{})['start']=sha(out/'start.png')
  mark('real_litehtml_engine_and_aurora_start_page')
  if a.case=='interactive':
   anchor=list(re.finditer(rb'BROWSER_ANCHOR point=(\d+),(\d+)',bytes(g.output)[b:]))[-1];x,y=map(int,anchor.groups());sb=len(g.output);click_xy(x,y);g.expect(b'BROWSER_LINK target=/web/reading.html',start=sb);g.expect(b'BROWSER_LOADED path=/web/reading.html',start=sb);mark('real_ps2_anchor_click')
   screenshot('reading-top');stroke('pgdn');g.expect(b'BROWSER_SCROLL value=',start=b);stroke('end');pump(g,.2);screenshot('reading-end');assert max(map(int,re.findall(rb'BROWSER_SCROLL value=(\d+)',bytes(g.output)[b:])))>0;mark('address_bar_and_long_document_scroll')
   sb=len(g.output);chord('alt','left');g.expect(b'BROWSER_LOADED path=/web/start.html',start=sb);sb=len(g.output);chord('alt','right');g.expect(b'BROWSER_LOADED path=/web/reading.html',start=sb);sb=len(g.output);chord('ctrl','r');g.expect(b'BROWSER_LOADED path=/web/reading.html',start=sb);mark('independent_back_forward_refresh')
   sb=len(g.output);chord('ctrl','t');g.expect(b'BROWSER_TAB active=1',start=sb);navigate('/web/garden.html');sb=len(g.output);chord('ctrl','tab');g.expect(b'BROWSER_TAB active=0',start=sb);g.expect(b'BROWSER_LOADED path=/web/reading.html',start=sb);screenshot('tabs');mark('two_tabs_independent_history')
   m=list(re.finditer(rb'BROWSER_POINT bookmark=(\d+),(\d+)',bytes(g.output)[b:]))[-1];sb=len(g.output);click_xy(*map(int,m.groups()));g.expect(b'BROWSER_BOOKMARK_ADDED path=/web/reading.html',start=sb);mark('real_session_bookmark_creation')
   navigate('/web/garden.html');image=screenshot('garden');assert b'images=1' in bytes(g.output)[b:];mark('css_layout_bmp_and_utf8',glyph_scope='DejaVu Latin/Greek; no full Unicode claim')
   for path in ['/web/start.html','/web/garden.html','/web/reading.html']*2:navigate(path)
   mark('repeated_navigation_releases_previous_document')
  elif a.case=='negative':
   # A linked stylesheet fails only after the engine has begun loading the page.
   # Preserve the rendered old page and its scroll, then exercise history and tabs.
   navigate('/web/reading.html');before_scroll=scroll_to_end()
   # The scrollbar thumb reaches the bottom only after the scrolled content was presented.
   before_frame=screenshot('before-failed-load',lambda im: im.getpixel((760,500))==(71,95,127))
   status_box=(28,557,360,574)
   old_status=before_frame.crop(status_box).tobytes()
   navigate('/web/external.html',b'Page error: Stylesheet rejected')
   after_frame=screenshot('after-failed-load',lambda im: im.crop(status_box).tobytes()!=old_status)
   before=before_frame.crop((70,220,730,500));after=after_frame.crop((70,220,730,500))
   assert before.tobytes()==after.tobytes(), 'failed load changed the rendered page'
   sb=len(g.output);chord('alt','left');g.expect(b'BROWSER_LOADED path=/web/start.html',start=sb)
   sb=len(g.output);chord('alt','right');g.expect(b'BROWSER_LOADED path=/web/reading.html',start=sb)
   assert scroll_to_end()==before_scroll
   sb=len(g.output);chord('ctrl','t');g.expect(b'BROWSER_TAB active=1',start=sb)
   sb=len(g.output);chord('ctrl','tab');g.expect(b'BROWSER_TAB active=0',start=sb);g.expect(b'BROWSER_LOADED path=/web/reading.html',start=sb)
   assert int(re.findall(rb'BROWSER_SCROLL value=(\d+)',bytes(g.output)[sb:])[-1])==before_scroll
   mark('failed_engine_load_preserves_page_history_scroll_and_tabs')
   cases=[('/web/missing.html',b'Page error: Page or resource missing'),('/web/broken.html',b'Page error: Unclosed markup rejected'),('/web/deep.html',b'Page error: HTML nesting budget exceeded'),('/web/huge.html',b'Page error: Resource byte budget exceeded'),('/web/script.html',b'Page error: Unsupported HTML tag: script'),('/web/badcss.html',b'Page error: Stylesheet rejected'),('/web/attr.html',b'Page error: Unsupported or excessive HTML attributes'),('/web/dimension.html',b'Page error: Unsupported or excessive HTML attributes'),('/web/exponent.html',b'Page error: Stylesheet rejected'),('/web/imports.html',b'Page error: Stylesheet import quota exceeded'),('/web/external.html',b'Page error: Stylesheet rejected'),('/bin/aurora.elf',b'Blocked: local /web pages only')]
   for path,wanted in cases:navigate(path,wanted);mark('reject_'+path.rsplit('/',1)[-1])
   navigate('/web/badimage.html');assert b'BROWSER_RESOURCE_REJECT image' in bytes(g.output)[b:] or b'BROWSER_RESOURCE_REJECT bmp-header' in bytes(g.output)[b:];mark('malformed_image_contained');navigate('/web/start.html');screenshot('error-recovery');mark('valid_navigation_after_rejected_input')
  finish(b);mark('normal_exit_exact_resource_return')
  if a.case=='lifecycle':
   for _ in range(2):b=start();finish(b)
   mark('three_launch_exit_cycles_exact_resources')
   b=start(True);pid=int(re.search(rb'\[loader\] started pid=(\d+)',bytes(g.output)[b:])[1]);command(g,f'kill {pid}',b'kill: accepted');command(g,f'wait {pid}',b'kind=killed');assert resources(g)==with_service;mark('killed_browser_full_resource_return')
   b=start(True);pid=int(re.search(rb'\[loader\] started pid=(\d+)',bytes(g.output)[b:])[1]);command(g,f'kill {service}',b'kill: accepted');command(g,f'wait {pid}',b'kind=exited code=72');command(g,f'wait {service}',b'kind=killed');reap_compositor(g,compositor);assert resources(g)==base;mark('display_death_browser_fails_closed_serial_survives');service, compositor = start_graphics(g);with_service=resources(g);b=start();finish(b);mark('new_browser_after_display_restart')
  stop_graphics(g, service, compositor);assert resources(g)==base;pump(g,.2);command(g,'sync',b'[files] sync=ok');mark('file_sync_and_serial_rescue_after_browser');report['status']='PASSED'
except Exception as error:report['error']=str(error);raise
finally:
 if g:(out/'serial.log').write_bytes(g.output);g.close()
 data=bytes(g.output) if g else b'';report['measurements']={'sampled_pages':[int(x) for x in re.findall(rb'BROWSER_SAMPLE pages=(\d+)',data)],'sampled_threads':[int(x) for x in re.findall(rb'BROWSER_SAMPLE[^\n]* threads=(\d+)',data)],'visual_cache_bytes':[int(x) for x in re.findall(rb'AURORA_CACHE bytes=(\d+)',data)],'absolute_peak':'NOT_RUN'}
 (out/'report.json').write_text(json.dumps(report,indent=2)+'\n')
print(report['status'])
