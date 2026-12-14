"""Observe real consumers and rendered output after shared in-game menu actions.

Requires an already reviewed Limbo gameplay capture. Never installs a package,
uses physical input, or calls window/input automation APIs. A dispatched action
or changed configuration alone is never counted as a functional PASS.
"""
import argparse,collections,csv,hashlib,json,re,shutil,statistics,time
from pathlib import Path
import numpy as np
from PIL import Image,ImageFilter
from menu_action import dispatch

class Suite:
    def __init__(self,root,evidence):
        self.root=root.resolve();self.user=self.root/'user';self.out=self.user/'menu-effects-evidence';self.out.mkdir(exist_ok=True)
        evidence=evidence.resolve()
        if not evidence.is_relative_to(self.user/'frames') or not evidence.is_file():raise ValueError('Gameplay evidence must be a capture from this run')
        self.action('catalog');self.catalog=json.loads((self.user/'menu-catalog.json').read_text())
        self.bylabel={x['label']:x for x in self.catalog};self.results={};self.steps=[];self.events=collections.deque(maxlen=30000);self.offset=0;self.pending=''
        previous=self.root/'menu-effects-review.json'
        if previous.exists():
            old=json.loads(previous.read_text());self.results=old['options'];self.steps=old['steps']
        self.evidence=str(evidence);self.save()
    def action(self,name):dispatch(self.root,name)
    def sample(self):
        rows=list(csv.DictReader((self.user/'samples.csv').open()))
        return next(r for r in reversed(rows) if r.get('state') and r.get('frames') and r.get('boot_seconds'))
    def read_events(self,start):
        path=self.user/'menu-consumers.tsv'
        if path.exists():
            with path.open(encoding='utf-8') as f:f.seek(self.offset);new=f.read();self.offset=f.tell()
            lines=(self.pending+new).split('\n');self.pending=lines.pop()
            for line in lines:
                try:
                    stamp,topic,payload=line.split('\t',2);self.events.append((int(stamp),topic,json.loads(payload)))
                except (ValueError,json.JSONDecodeError):pass
        out=collections.defaultdict(list)
        for stamp,topic,payload in self.events:
            if stamp>=start:out[topic].append(dict(payload,utc_ms=stamp))
        return dict(out)
    def pause(self):self.action('pause');self.action('assert_paused')
    def resume(self):self.action('resume');self.action('assert_running')
    def set(self,label,value):
        row=self.bylabel[label];index=row['values'].index(str(value)) if not isinstance(value,int) else value
        self.action(f"setting/{row['index']}/{index}")
    def configure(self,values):
        self.pause()
        for label,value in values.items():self.set(label,value)
        self.resume()
    def capture(self,name):
        before=time.time();(self.user/'capture.request').write_text('1')
        deadline=time.monotonic()+12
        while time.monotonic()<deadline:
            files=sorted((self.user/'frames').glob('*.png'),key=lambda x:x.stat().st_mtime,reverse=True)
            if files and files[0].stat().st_mtime>=before:
                try:
                    with Image.open(files[0]) as im:im.load();rgb=np.asarray(im.convert('RGB')).astype(np.int16)
                    target=self.out/(re.sub('[^A-Za-z0-9_-]','_',name)+'.png');shutil.copy2(files[0],target)
                    color=(rgb[:,:,0]>100)&(rgb[:,:,1]>60)&(rgb[:,:,2]<90)&(rgb[:,:,0]>rgb[:,:,2]*1.5)
                    green=(rgb[:,:,1]>90)&(rgb[:,:,1]>rgb[:,:,0]*1.5)&(rgb[:,:,1]>rgb[:,:,2]*1.5)
                    yy,xx=np.nonzero(color)
                    return dict(path=str(target),sha256=hashlib.sha256(target.read_bytes()).hexdigest(),size=[rgb.shape[1],rgb.shape[0]],
                        colored_pixels=int(color.sum()),green_pixels=int(green.sum()),color_bbox=[int(xx.min()),int(yy.min()),int(xx.max()),int(yy.max())] if len(xx) else None,
                        top_black=float(np.mean(np.max(rgb[:100,:,:],axis=2)==0)),bottom_black=float(np.mean(np.max(rgb[-100:,:,:],axis=2)==0)))
                except (OSError,ValueError):pass
            time.sleep(.1)
        raise TimeoutError('No fresh capture')
    def phase(self,name,seconds=3):
        time.sleep(.3);start=int(time.time()*1000);a=self.sample();time.sleep(seconds);b=self.sample()
        image=self.capture(f'{len(self.steps):03}_{name}')
        elapsed=float(b['boot_seconds'])-float(a['boot_seconds'])
        result=dict(name=name,start_utc_ms=start,end_utc_ms=int(time.time()*1000),fps=(int(b['frames'])-int(a['frames']))/elapsed if elapsed else 0,
            frames=int(b['frames'])-int(a['frames']),image=image,consumers=self.read_events(start))
        # Reconfiguration can complete while paused, before resume. Retain the
        # actual consumer's last applied state rather than reading g_cfg.
        result['consumer_state']={topic:dict(payload,utc_ms=stamp) for stamp,topic,payload in self.events}
        try:
            import psutil
            from sample_thread_cpu import snapshot
            owned=[p.info['pid'] for p in psutil.process_iter(['pid','exe'],ad_value='') if p.info['exe'] and Path(p.info['exe']).resolve()==self.root/'runtime/rpcs3_uwp_gameplay.exe']
            if len(owned)!=1:raise RuntimeError('Owned emulator PID is not unique')
            result['threads']=[dict(tid=k[0],name=v[1]) for k,v in snapshot(owned[0]).items()]
        except Exception as e:result['thread_observation_error']=str(e)
        self.steps.append(result);self.save();return result
    def pair(self,label,a,b,seconds=3):
        row=self.bylabel[label];original=row['current'];self.configure({label:a});left=self.phase(label+'_A',seconds)
        self.configure({label:b});right=self.phase(label+'_B',seconds);self.configure({label:original})
        return left,right
    def record(self,label,status,detail,phases=()):
        self.results[label]=dict(status=status,detail=detail,phases=[x['name'] for x in phases]);self.save()
        print(status,label,detail,flush=True)
    def check(self,label,condition,detail,phases):self.record(label,'PASS_OBSERVED_EFFECT' if condition else 'FAIL_EFFECT',detail,phases)
    def save(self):
        report=dict(run=str(self.root),installed=False,physical_input=False,gameplay_evidence=self.evidence,
            scope='Windows native game core, same shared menu callbacks, real rendered/PCM/input/timing consumers. Xbox XAML activation and physical display synchronization not validated.',
            configuration_catalog=self.catalog,options=self.results,steps=self.steps)
        (self.root/'menu-effects-review.json').write_text(json.dumps(report,indent=2))
        lines=['# Limbo D3D12: real menu effects','',report['scope'],'',
               'No package or certificate installed. Private desktop and scripted virtual controller; physical input disabled.',
               '',f'Gameplay evidence: [{Path(self.evidence).name}]({Path(self.evidence).as_posix()})','',
               '| Control/action | Result | Evidence / limitation |','| --- | --- | --- |']
        for label,result in self.results.items():
            clean=lambda s:str(s).replace('|','/').replace('\n',' ')
            lines.append('| '+ ' | '.join(map(clean,[label,result['status'],result['detail']]))+' |')
        lines+=['','PASS_OBSERVED_EFFECT requires a consumer, pixel, PCM, topology or timing assertion. A changed configuration is insufficient.',
                'Sampler descriptor changes do not guarantee a visible improvement for textures without suitable mipmaps. Diagnostic notification events are not real compiler, trophy or RPCN operations.',
                'Internal scaling is checked by resolution_scale_effects.py when available; unsupported controls are never a functional PASS. VSync has GPU component policy checks only; packaged/Xbox display synchronization remains unverified.','']
        (self.root/'menu-effects-review.md').write_text('\n'.join(lines),encoding='utf-8')
    @staticmethod
    def values(phase,topic,key):
        values=[x[key] for x in phase['consumers'].get(topic,[]) if key in x]
        if not values and topic=='audio_configuration':
            state=phase.get('consumer_state',{}).get(topic,{})
            if key in state:values=[state[key]]
        return values
    def graphics(self):
        for label in ['Resolution scale','Resolution scale threshold']:
            row=self.bylabel[label]
            if not row.get('enabled',True):
                self.pause();self.set(label,(row['current']+1)%len(row['values']));self.action('catalog');self.resume()
                current=next(x for x in json.loads((self.user/'menu-catalog.json').read_text()) if x['label']==label)
                self.record(label,'UNSUPPORTED_NATIVE_DISABLED' if current['current']==row['current'] else 'FAIL_GUARD','Internal framebuffer scaling is not implemented in native D3D12; no configuration-only pass.')
        a,b=self.pair('Frame limit','30','60',6)
        self.check('Frame limit',25<a['fps']<35 and b['fps']>50,f"Measured publication rates {a['fps']:.2f} vs {b['fps']:.2f} FPS",[a,b])
        for value in ['Nearest','Bilinear','FSR']:
            row=self.bylabel['Output scaling'];choice=row['values'][-1] if value=='FSR' else next((x for x in row['values'] if x.lower()==value.lower()),None)
            if choice is None:continue
            self.configure({'Output scaling':choice});p=self.phase('output_'+value)
            mode={'Nearest':0,'Bilinear':1,'FSR':2}[value]
            ok=mode in self.values(p,'gpu_presentation','mode') and (mode!=2 or True in self.values(p,'gpu_presentation','fsr1_easu_rcas'))
            self.check('Output scaling '+value,ok,'Real presentation pass observed; pixel kernels separately checked by GPU readback',[p])
        a,b=self.pair('FSR sharpening',0,len(self.bylabel['FSR sharpening']['values'])-1)
        self.check('FSR sharpening',0 in self.values(a,'gpu_presentation','sharpness') and 1 in self.values(b,'gpu_presentation','sharpness'),'RCAS dispatch constants applied during FSR gameplay; GPU test verifies pixel difference',[a,b])
        self.configure({'Stats overlay':0,'Output scaling':'Bilinear'});self.action('canvas_4_3')
        a,b=self.pair('Stretch to the screen',0,1)
        self.check('Stretch to the screen',a['image']['size']==[1280,960] and a['image']['top_black']>.999 and a['image']['bottom_black']>.999 and b['image']['top_black']<.99,'4:3 diagnostic host canvas: actual black bars vs filled image',[a,b])
        self.action('canvas_default');self.configure({'Stats overlay':1})
        a,b=self.pair('Anisotropic filter',0,4)
        aniso=self.values(b,'gpu_sampler','anisotropy')
        self.check('Anisotropic filter',16 in aniso,'Actual bound D3D12 sampler observed at 16x; angled-texture visual benefit is workload dependent',[a,b])
        a,b=self.pair('Texture LOD bias',4,8)
        biases=self.values(b,'gpu_sampler','bias')
        if biases and max(biases)>1:
            self.check('Texture LOD bias',True,'Bound sampler bias changed; image effect still depends on mipmapped textures',[a,b])
        else:self.record('Texture LOD bias','NO_MIP_EFFECT_OBSERVED','Limbo samplers in this window may have no mip chain; not certified by configuration change',[a,b])
        a,b=self.pair('VSync',0,2)
        self.record('VSync','HOST_DISPLAY_NOT_EXERCISED','Offscreen game publication has no DXGI swapchain; queue policy component test passes, Xbox/packaged display synchronization remains unverified',[a,b])
        if self.bylabel['Resolution scale'].get('enabled',True):
            from resolution_scale_effects import run
            run(self)
    def overlays(self):
        a,b=self.pair('Stats overlay',0,1)
        self.check('Stats overlay',a['image']['colored_pixels']==0 and b['image']['colored_pixels']>100,'Actual overlay pixels disappear and return',[a,b])
        self.configure({'Framerate graph':0,'Frame time graph':0,'Stats overlay':1})
        for label in ['Stats detail','Framerate graph','Frame time graph','Framerate graph detail','Frame time graph detail','Framerate graph points','Frame time graph points','Position','Center horizontally','Center vertically','Horizontal margin','Vertical margin','Font size','Opacity','Update interval']:
            row=self.bylabel[label]
            if 'graph detail' in label.lower() or 'graph points' in label.lower() or label=='Opacity':self.configure({'Framerate graph':1,'Frame time graph':1})
            if label in ['Position','Center horizontally','Center vertically','Horizontal margin','Vertical margin','Font size','Update interval']:
                self.configure({'Framerate graph':0,'Frame time graph':0,'Center horizontally':0,'Center vertically':0,'Stats detail':3})
            if label=='Framerate graph':self.configure({'Frame time graph':0})
            if label=='Frame time graph':self.configure({'Framerate graph':0})
            a,b=self.pair(label,0,len(row['values'])-1,8 if label=='Update interval' else 3)
            ua=a['consumers'].get('ui_draws',[]);ub=b['consumers'].get('ui_draws',[])
            if label=='Opacity':ok=ua and ub and max(x['alpha'] for x in ua)==0 and max(x['alpha'] for x in ub)>.5 and a['image']['colored_pixels']==0 and b['image']['colored_pixels']>100
            elif 'points' in label:
                expected=int(row['values'][-1]);ok=any(expected in x['lines'] for x in ub)
            elif label in ['Framerate graph','Frame time graph']:ok=ua and ub and not any(x['lines'] for x in ua) and any(x['lines'] for x in ub)
            elif label=='Update interval':
                ha=len({x['geometry_hash'] for x in ua});hb=len({x['geometry_hash'] for x in ub});ok=ha>hb*1.5
            else:
                structural=lambda items:{(x['commands'],x['vertices'],x['guide_vertices'],tuple(x['bbox'])) for x in items}
                ok=ua and ub and structural(ua)!=structural(ub)
            self.check(label,bool(ok),'Compiled UI geometry and captured pixels checked, not configuration values',[a,b])
    def audio(self):
        a,b=self.pair('Volume','0','100')
        ra=self.values(a,'audio_pcm','rms');rb=self.values(b,'audio_pcm','rms')
        self.check('Volume',bool(ra and rb and max(ra)==0 and max(rb)>0),'Real mixed PCM RMS at 0% vs 100%; only the test mastering voice is silent',[a,b])
        self.configure({'Volume':'100','Audio buffering':1,'Time stretching':1})
        for label,av,bv,key in [('Audio buffering',0,1,'buffering'),('Audio buffer length',0,7,'duration_us'),('Time stretching',0,1,'stretching'),('Time stretching threshold',0,20,'threshold')]:
            if label=='Time stretching threshold':self.configure({'Time stretching':1})
            a,b=self.pair(label,av,bv);aa=self.values(a,'audio_configuration',key);bb=self.values(b,'audio_configuration',key)
            self.check(label,bool(aa and bb and aa[-1]!=bb[-1]),'Real audio backend configuration/reallocation observed while game audio runs',[a,b])
        self.configure({'Volume':'0','Time stretching':self.bylabel['Time stretching']['current']})
    def input(self):
        self.configure({'Input debug overlay':1,'Debug overlay':0})
        a=self.phase('pad_neutral');(self.user/'controller.axes').write_text('12000 0 0 0');time.sleep(.5);b=self.phase('pad_axis')
        (self.user/'controller.axes').write_text('0 0 0 0')
        changed={tuple(x.get('axis'+str(i),0) for i in range(4)) for x in a['consumers'].get('input_state',[])}!={tuple(x.get('axis'+str(i),0) for i in range(4)) for x in b['consumers'].get('input_state',[])}
        self.check('Input debug overlay',changed and b['image']['green_pixels']>20,'Real virtual-controller state and rendered input text changed',[a,b])
        self.configure({'Input debug overlay':0});a,b=self.pair('Debug overlay',0,1)
        self.check('Debug overlay',a['image']['green_pixels']==0 and b['image']['green_pixels']>20,'Native backend debug text appears and disappears',[a,b])
        a,b=self.pair('Controller poll sleep',0,6)
        aa=self.values(a,'pad_poll','elapsed_us');bb=self.values(b,'pad_poll','elapsed_us')
        self.check('Controller poll sleep',bool(aa and bb and statistics.median(bb)>statistics.median(aa)+2000),'Measured real pad-thread wait duration changed',[a,b])
        a,b=self.pair('Controller thread mode',0,len(self.bylabel['Controller thread mode']['values'])-1)
        names=lambda p:{t['name'] for t in p.get('threads',[]) if 'pad' in t['name'].lower() or 'input' in t['name'].lower()}
        self.check('Controller thread mode',bool(self.values(a,'pad_poll','mode') and self.values(b,'pad_poll','mode') and self.values(a,'pad_poll','mode')[-1]!=self.values(b,'pad_poll','mode')[-1] and names(a)!=names(b)),f'Actual pad mode and host worker topology changed: {names(a)} -> {names(b)}',[a,b])
        self.configure({'Keep controllers connected':0});(self.user/'controller.disconnected').write_text('1');a=self.phase('disconnected',4)
        self.configure({'Keep controllers connected':1});b=self.phase('forced_connected',4);(self.user/'controller.disconnected').unlink(missing_ok=True)
        ca=self.values(a,'pad_poll','connected');cb=self.values(b,'pad_poll','connected')
        self.check('Keep controllers connected',bool(ca and cb and max(cb)>min(ca)),'Real XInput disconnect/PadHandler forced-connection branch exercised',[a,b]);self.configure({'Keep controllers connected':0})
    def notifications(self):
        self.configure({'Stats overlay':0,'Input debug overlay':0,'Debug overlay':0})
        for label,event in [('Shader compile hint','shader_hint_event'),('PPU compile hint','ppu_hint_event'),('Pressure sensitivity hint','pressure_hint_event'),('Analog limiter hint','limiter_hint_event')]:
            self.configure({label:0});self.action(event);a=self.phase(label+'_event_off',1)
            self.configure({label:1});self.action(event);b=self.phase(label+'_event_on',1)
            ua=a['consumers'].get('ui_draws',[]);ub=b['consumers'].get('ui_draws',[])
            self.check(label,bool(ua and ub and max(x['vertices'] for x in ub)>max(x['vertices'] for x in ua)),'Diagnostic event invokes the real notification producer during gameplay; not an actual trophy/network/compiler operation',[a,b])
            if event=='ppu_hint_event':self.action('ppu_hint_clear')
            time.sleep(6)
        self.configure({'Stats overlay':1})
    def remaining(self):
        topics={'Vblank rate':('vblank_event','scheduled_period_us'),'Vblank NTSC fixup':('vblank_event','scheduled_period_us'),'Driver wake-up delay':('rsx_wake','wait_us'),'Max CPU preemptions':('cpu_preemption','effective_count'),'Preferred SPU threads':('spu_issue','limit'),'Max SPURS threads':('spurs_group','effective_max'),'Sleep timers accuracy':('ppu_sleep','elapsed_us'),'Accurate RSX reservation access':('rsx_reservation','enabled')}
        conditional={'Trophy popups':'This Limbo Trial has no trophy award in the tested interval.','RPCN popups':'No RPCN account/network event; no messages or account actions sent.','Auto save / load hint':'No guest save-data indicator event observed in idle Limbo.','Fatal error hints':'No fatal error injected into gameplay.','Music during boot':'Boot-only content; no music event during gameplay.','SPU savestate compatible mode':'Deferred boot mode; save/load round-trip is tested separately.'}
        for row in self.catalog:
            label=row['label']
            if label in self.results or label=='Output scaling':continue
            if label in ['Sleep timers accuracy','Driver wake-up delay','Vblank rate','Vblank NTSC fixup','Max CPU preemptions']:
                self.record(label,'PENDING_ADVANCED_TEST','Run --group advanced for actual scheduler-operation assertions; timer jitter alone is insufficient.')
                continue
            try:
                if row.get('enabled',True):
                    av,bv=(0,2) if label=='Vblank rate' else (0,len(row['values'])-1)
                    a,b=self.pair(label,av,bv,4)
                    if label in topics:
                        topic,key=topics[label];aa=self.values(a,topic,key);bb=self.values(b,topic,key)
                        changed=aa and bb and statistics.median(aa)!=statistics.median(bb)
                        self.record(label,'OBSERVED_CONSUMER_CHANGE' if changed else 'EXERCISED_NO_TRIGGER_EVIDENCE','Actual execution observed where the Limbo workload triggers the consumer; no configuration-only certification',[a,b])
                    else:self.record(label,'CONDITIONAL_NOT_CERTIFIED',conditional.get(label,'No dedicated real-effect assertion for this workload'),[a,b])
            except Exception as e:self.record(label,'ERROR',str(e))
        scale=[self.results.get('Output scaling '+x,{}).get('status') for x in ['Nearest','Bilinear','FSR']]
        self.record('Output scaling','PASS_OBSERVED_EFFECT' if scale==['PASS_OBSERVED_EFFECT']*3 else 'FAIL_EFFECT','All three presentation algorithms checked')
    def runtime(self):
        self.action('diagnostics');return json.loads((self.user/'menu-runtime.json').read_text())
    def advanced(self):
        # Compare actual scheduler operations, never timer jitter or config alone.
        cases=[('Sleep timers accuracy',0,2,'ppu_sleep','scheduler_wait_us'),
               ('Driver wake-up delay',0,7,'rsx_wake','wait_us'),
               ('Vblank rate',0,2,'vblank_event','scheduled_period_us'),
               ('Vblank NTSC fixup',0,1,'vblank_event','scheduled_period_us'),
               ('Max CPU preemptions',0,6,'cpu_preemption','effective_count')]
        for label,av,bv,topic,key in cases:
            a,b=self.pair(label,av,bv,8)
            aa=self.values(a,topic,key);bb=self.values(b,topic,key)
            if not aa or not bb:
                self.record(label,'EXERCISED_NO_TRIGGER_EVIDENCE','No matching real consumer operation in both windows',[a,b]);continue
            ma,mb=statistics.median(aa),statistics.median(bb)
            if label=='Sleep timers accuracy':ok=max(aa)>0 and max(bb)==0
            elif label=='Driver wake-up delay':ok=ma<50 and mb>=300
            elif label=='Vblank rate':ok=1.8<ma/mb<2.2
            elif label=='Vblank NTSC fixup':ok=10<abs(ma-mb)<50
            else:
                if max(bb)==0:
                    self.record(label,'ADAPTIVE_NO_PREEMPTION_TRIGGER','Shared native pacing controller executed; selected zero yields under this workload. Positive preemption effect not certified.',[a,b]);continue
                ok=max(aa)==0 and max(bb)>0
            self.check(label,ok,f'Actual {topic}.{key} medians {ma} vs {mb}',[a,b])
    @staticmethod
    def eyes(path):
        with Image.open(path) as im:
            gray=im.convert('L');a=np.asarray(gray).astype(int);blur=np.asarray(gray.filter(ImageFilter.BoxBlur(5))).astype(int)
        h,w=a.shape;mask=(a>165)&(blur<85)
        mask[:int(h*.35)]=False;mask[int(h*.9):]=False;mask[:,:int(w*.2)]=False;mask[:,int(w*.8):]=False
        points=set(zip(*np.nonzero(mask)));components=[]
        while points:
            seed=points.pop();stack=[seed];part=[seed]
            while stack:
                y,x=stack.pop()
                for dy in [-1,0,1]:
                    for dx in [-1,0,1]:
                        p=(y+dy,x+dx)
                        if p in points:points.remove(p);stack.append(p);part.append(p)
            if 2<=len(part)<=60:components.append(np.mean(part,axis=0))
        pairs=[]
        for i,p in enumerate(components):
            for q in components[i+1:]:
                if 4<abs(p[1]-q[1])<35 and abs(p[0]-q[0])<12:
                    y,x=np.mean([p,q],axis=0);body=a[int(y)+8:min(h,int(y)+100),max(0,int(x)-12):int(x)+12]
                    if body.size:pairs.append((float(np.mean(body<60)),float(x),float(y)))
        return max(pairs) if pairs else None
    @staticmethod
    def background_shift(left,right):
        def field(path):
            with Image.open(path) as im:
                im=im.convert('L').resize((480,270));a=np.asarray(im,dtype=float)[85:235,50:350]
            a-=a.mean();return a*np.outer(np.hanning(a.shape[0]),np.hanning(a.shape[1]))
        a,b=field(left),field(right);cross=np.fft.fft2(a)*np.conj(np.fft.fft2(b));cross/=np.maximum(np.abs(cross),1.e-12)
        peak=np.unravel_index(np.argmax(np.abs(np.fft.ifft2(cross))),a.shape)
        return [int(p-n if p>n//2 else p)*4 for p,n in zip(peak,a.shape)]
    def wait_reboot(self,timeout=120):
        deadline=time.monotonic()+timeout
        while time.monotonic()<deadline:
            try:
                self.action('assert_running');a=self.sample();time.sleep(2);b=self.sample()
                if int(b['frames'])>int(a['frames']):return
            except (RuntimeError,TimeoutError):pass
            time.sleep(.5)
        raise TimeoutError('Game did not resume producing frames')
    def actions(self):
        self.configure({'Stats overlay':0,'Debug overlay':0,'Input debug overlay':0})
        self.pause();before=self.runtime();a=self.capture('pause_before');time.sleep(2);self.action('native_refresh');time.sleep(1);b=self.capture('pause_after');after=self.runtime()
        with Image.open(a['path']) as ai,Image.open(b['path']) as bi:
            frozen=np.array_equal(np.asarray(ai)[450:1000,600:1300],np.asarray(bi)[450:1000,600:1300])
        self.resume();p=self.phase('resumed');resumed=self.runtime()
        self.check('ACTION PauseResume',before['produced']==after['produced'] and resumed['produced']>after['produced'] and frozen,'Guest GPU frame production stopped; gameplay ROI froze; frames advanced after resume',[p])
        previous=set((self.user/'screenshots').rglob('*.png'));self.pause();self.action('screenshot');self.resume();p=self.phase('screenshot')
        fresh=set((self.user/'screenshots').rglob('*.png'))-previous
        valid=False
        for path in fresh:
            with Image.open(path) as im:im.load();valid=valid or im.size==(1920,1080)
        self.check('ACTION Screenshot',valid,'New decoded full-size screenshot of a real completed gameplay frame',[p])
        self.pause();self.action('trophies');availability=(self.user/'trophies-availability.txt').read_text()
        self.record('ACTION Trophies','NOT_AVAILABLE_FOR_TITLE' if availability=='unavailable' else 'PASS_SHARED_SCREEN','Trophy availability is taken from the actual loaded title; no synthetic award')
        self.action('friends');self.record('ACTION Friends','PASS_OFFLINE_SCREEN_ONLY','Shared offline screen opened/closed; no account login, network messages or RPCN online functions tested')
        self.action('load_list');self.record('ACTION LoadList','PASS_SHARED_SCREEN','The actual load-state list was opened and closed; XAML focus is not certified')
        self.resume();a=self.phase('save_position_A')
        self.pause();self.action('save');self.action('assert_save');self.wait_reboot();saved=self.phase('save_rebooted_position_A')
        (self.user/'controller.axes').write_text('-32767 0 0 0');time.sleep(2);(self.user/'controller.axes').write_text('0 0 0 0');moved=self.phase('moved_away_from_save')
        self.pause();self.action('load');self.wait_reboot();loaded=self.phase('loaded_position_A')
        ea=self.eyes(saved['image']['path']);eb=self.eyes(moved['image']['path']);ec=self.eyes(loaded['image']['path'])
        moved_shift=self.background_shift(saved['image']['path'],moved['image']['path']);loaded_shift=self.background_shift(saved['image']['path'],loaded['image']['path'])
        changed=bool(ea and eb and abs(ea[1]-eb[1])>10) or max(map(abs,moved_shift))>12
        restored=bool(ea and ec and abs(ea[1]-ec[1])<15) and max(map(abs,loaded_shift))<12
        detail=f'Player eye locations A/moved/loaded={ea}/{eb}/{ec}; background shifts moved/loaded={moved_shift}/{loaded_shift}'
        self.check('ACTION SaveLoad',changed and restored,detail,[a,saved,moved,loaded])
        self.record('SPU savestate compatible mode','PASS_SAVE_ROUND_TRIP' if changed and restored else 'FAIL_EFFECT','Compatible LLVM mode was used for real save/reboot/load and visual state restoration',[saved,moved,loaded])
        self.pause();self.action('restart');self.wait_reboot();restart=self.phase('restart')
        self.check('ACTION Restart',restart['frames']>0,'Game actually stopped, booted again and produced new frames',[restart])
        self.pause();self.action('stop');self.action('assert_stopped');before=self.runtime();time.sleep(2);after=self.runtime()
        self.check('ACTION Stop',before['produced']==after['produced'],'Emulator stopped and guest GPU publication remained stopped',[])

def main():
    p=argparse.ArgumentParser(description=__doc__);p.add_argument('--run',required=True,type=Path);p.add_argument('--gameplay-evidence',required=True,type=Path)
    p.add_argument('--group',choices=['all','graphics','overlays','audio','input','notifications','remaining','advanced','actions'],default='all');a=p.parse_args();s=Suite(a.run,a.gameplay_evidence)
    try:
        for group in ['graphics','overlays','audio','input','notifications','remaining','advanced','actions'] if a.group=='all' else [a.group]:
            try:getattr(s,group)()
            except Exception as e:s.record('GROUP '+group,'ERROR',str(e))
    finally:
        (s.user/'controller.buttons').write_text('0');(s.user/'controller.axes').write_text('0 0 0 0');(s.user/'controller.disconnected').unlink(missing_ok=True)
        s.save()
    failed=[k for k,v in s.results.items() if v['status'].startswith(('FAIL','ERROR'))]
    print('MENU_EFFECTS_REVIEW',s.root/'menu-effects-review.json','failures=',failed)
    return bool(failed)
if __name__=='__main__':raise SystemExit(main())
