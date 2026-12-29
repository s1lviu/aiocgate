// Optional, offline browser smoke test with a simulated board.
const {chromium}=require('playwright');
const assert=require('node:assert/strict');
const fs=require('node:fs');
const path=require('node:path');
const zlib=require('node:zlib');
const source=fs.readFileSync(path.join(__dirname,'..','main','admin.c'),'utf8');
const csp=source.match(/"(default-src [^"]+)"/)[1];
const html=fs.readFileSync(path.join(__dirname,'..','main','index.html'),'utf8');
const state={call:'YO0GW-10',version:'2.0.0-beta.19',server:'euro.aprs2.net',rfPositions:0,digiTx:0,kissTx:0,recoveries:1,up:97645,audio:1,wifi:1,is:3,learned:1,autoTx:0,loud:0,
  rxGain:1024,decoderPeak:16320,rxUnity:1,
  txSaved:0,txPending:0,txSaveError:0,
  audioSec:97640,usbStarts:1,wifiLosses:2,sessions:3,peak:4080,rms:411,clip:0,dcd:0,idle:1,errors:0,rx:2411,bad:22,sent:2125,blocked:1,
  duplicates:0,lost:0,tx:34,mode:1,ptt:0,hid:1,txerr:0,decision:'eligible',rfReason:'path',eligible:2,
  refused:7,chip:34,rssi:-42,beacons:4,reports:4,telemetry:0,tlmOn:0,ota:1,level:2000,
  lead:300,tail:50,noise:1280,heap:158240,stage:0,usb_rc:0,updating:0,
  heard:[{id:'YO0MOB-7',count:14,path:'',age:26,local:1,direct:26,repeated:188,online:-1,locality:"eligible",distance:3400,fixAge:180,lat:45.028,lon:25.018},
         {id:'YO0ABC-9',count:5,path:'WIDE1-1*',age:185,local:0,direct:-1,repeated:185,online:-1,locality:"nonlocal",distance:-1,fixAge:-1},
         ...[['YO0HIL-2',57,11,'WIDE1-1*',45.07,24.92,10000],['YO0TRK-1',121,24,'',44.984,24.968,3100],
          ['YO0CAR-8',299,3,'WIDE2-1*',44.95,25.09,9000],['YO0TH-5',422,6,'',45.041,25.082,7900],
          ['YO0MTN-3',511,9,'',44.927,24.93,9800]].map(([id,age,count,path,lat,lon,distance])=>({
            id,age,count,path,lat,lon,distance,fixAge:age,local:+!path,direct:path?-1:age,
            repeated:path?age:-1,online:-1,locality:path?'nonlocal':'eligible'}))]};
const initialHeard=state.heard;
const profile={call:state.call,lat:'4500.00N',lon:'02500.00E',model:'DM-1701',comment:'ESP32-S3 AIOC',host0:'euro.aprs2.net',port0:14580,host1:'noam.aprs2.net',port1:14580,tlm:0,minutes:0,digi:0,kiss:0};
const activity={mail:[{age:87,state:0,rf:0,id:'AB',ticket:5,peer:'YO0MOB-7',text:'Good copy from the trail.'},{age:9,state:1,rf:0,id:'AB10',attempts:1,ticket:9,peer:'YO0MOB-7',text:'Thanks for the report.'}],
  log:[{age:7,path:'RF>IS',reason:'sent',line:'YO0MOB-7>APRS,qAR,YO0GW-10:>Test <img src=x>'}],
  traffic:Array.from({length:288},(_,i)=>{
    const rx=Math.round(9+4*Math.sin(i/3)+2*Math.cos(i/2)+i*13%5+9*(i%17===2));
    return [rx,Math.max(0,rx-2-i%4),+(i%13===1)];
  })};
(async()=>{
  const browser=await chromium.launch({executablePath:process.env.CHROMIUM});
  try{
    for (const width of [1280,375]){
      const secure=width===1280;
      const origin=secure?'https://igate.local':'http://igate.local';
      state.mode=state.autoTx=state.txSaved=1;
      state.rfId=state.rfSent=state.rfNext=0;
      const p=await browser.newPage({viewport:{width,height:width>900?960:812}});
      p.setDefaultTimeout(5000);
      const errors=[];
      p.on('pageerror',e=>{errors.push(e.message);console.error(e.message)});
      let offline=false,updates=0,sent=[],saved=[],tiles=0,localTiles=false;
      let tuned=false, started=0, pings=0, stops=0, monitorReads=0;
      await p.route('**/*',route=>{
        const req=route.request(), url=new URL(req.url());
        if (url.origin==='https://tile.openstreetmap.org'){
          assert.equal(req.method(),'GET');
          assert.equal(req.headers().referer,origin+'/');
          assert(!url.search);
          tiles++;
          if(localTiles)return route.fulfill({contentType:'image/svg+xml',
            body:'<svg xmlns="http://www.w3.org/2000/svg" width="256" height="256"><rect width="256" height="256" fill="#e7f2ef"/></svg>'});
          return route.abort();
        }
        if (url.origin!==origin)return route.abort();
        if (url.pathname.startsWith('/leaflet-1.9.4.')){
          const ext=url.pathname.endsWith('.css')?'css':'js';
          return route.fulfill({contentType:ext==='css'?'text/css':'text/javascript',
            body:zlib.gunzipSync(fs.readFileSync(path.join(__dirname,'..','main','leaflet.'+ext+'.gz')))});
        }
        if (url.pathname==='/')return route.fulfill({contentType:'text/html; charset=utf-8',headers:{'Referrer-Policy':'strict-origin-when-cross-origin','Content-Security-Policy':csp},body:html});
        assert.equal(req.headers().authorization,undefined);
        if (url.pathname==='/state'){monitorReads++;if(offline)return route.abort();return route.fulfill({json:state})}
        if (url.pathname==='/profile')return route.fulfill({json:profile});
        if (url.pathname==='/activity')return route.fulfill({json:activity});
        assert.equal(req.headers()['x-aiocgate'],'1');
        assert.equal(req.headers().origin,url.origin);
        if(url.pathname==='/update'){updates++;assert.equal(req.postDataBuffer().length,4096);return route.fulfill({status:400})}
        if(url.pathname==='/message')sent.push(req.postData());
        if(url.pathname==='/settings')saved.push(req.postData());
        if (url.pathname==='/tx'){
          if (req.postData()==='RF TEST'){
            assert(state.autoTx && !state.rfId);
            state.rfId=state.rfSent=0x0123abcd;
            state.rfNext=state.up+301;
            return route.fulfill({body:'OK'});
          }
          if (req.postData()==='AUTO RESUME'){
            state.txSaved=state.mode=state.autoTx=1;return route.fulfill({body:'OK'});
          }
          if (req.postData()==='LIVE SUPERVISED DIRECT'){
            started++;state.mode=1;return route.fulfill({body:'PING 10000003'});
          }
          assert.equal(req.postData(),'PING 10000003');
          pings++;return route.fulfill({json:state});
        }
        if (url.pathname==='/stop'){state.mode=state.autoTx=state.txSaved=state.txPending=0;stops++}
        if (url.pathname==='/restart'){
          assert.equal(req.postData(),'RESTART');
          assert.equal(state.txSaved,1);
          state.mode=state.autoTx=state.learned=state.noise=0;
          state.txPending=1;
        }
        if (url.pathname==='/tune'){
          if (req.postData()==='RX AUTO'){
            assert.equal(state.mode,0);
            state.noise=state.learned=0;
          }else tuned=req.postData()==='SET 2000 300 50 1280';
        }
        return route.fulfill({body:'OK'});
      });
      await p.goto(origin+'/');
      await p.waitForSelector('#graphs svg');
      const fit=async()=>assert(await p.evaluate(()=>document.documentElement.scrollWidth<=innerWidth),'Overflow at '+width+' on '+p.url());
      const visit=async id=>{
        if(await p.isVisible('#openNav'))await p.click('#openNav');
        await p.click('nav [href="#'+id+'"]');
        await p.waitForSelector('#'+id);await fit();
      };
      const capture=async (name,fullPage=true)=>{
        if(process.env.PANEL_PREVIEW)await p.screenshot({path:path.join(process.env.PANEL_PREVIEW,name+'-'+width+'.png'),fullPage});
      };
      assert(monitorReads>0);
      assert.equal(await p.innerText('#peak'),'-6.1 dBFS');
      assert.match(await p.innerText('#current'),/12\.0 dB/);
      assert(await p.locator('#loud').isHidden());
      assert(await p.locator('#controls').isVisible() && await p.locator('#stop').isVisible());
      assert.equal(await p.locator('input[type=password]:visible').count(),0);
      assert.equal(await p.locator('#settings input[type=password]').count(),secure?1:0);
      assert.equal(p.url(),origin+'/');
      assert.equal(await p.locator('#msg').textContent(),'');
      assert.equal(await p.locator('a[href="https://www.qrz.com/db/YO6SAY"]').count(),1);
      assert.equal(await p.locator('a[href="https://buymeacoffee.com/silviu"]').count(),1);
      await fit();await capture('overview');
      for(const testWidth of [320,768,1024,1440,width]){
        await p.setViewportSize({width:testWidth,height:width>900?960:812});
        await fit();
      }
      assert.equal(await p.locator('#recent tr').count(),5);
      await p.click('[data-bins="12"]');
      await p.locator('#graphs').press('ArrowLeft');
      assert.match(await p.innerText('#graphs output'),/Received/);
      await p.click('[data-bins="288"]');
      assert.equal(await p.innerText('#duration'),'Last 24 hours');
      await visit('stations');
      assert.equal(await p.locator('#heard tr').count(),7);
      assert.deepEqual(await p.locator('#heard tr').first().locator('td').allTextContents(),
        ['YO0MOB-7','26 s','26 s','3 min','—','14','Direct','3.4 km','3 min','Yes']);
      assert(await p.locator('#cal').isDisabled());
      assert(await p.locator('.table').evaluate(t=>t.scrollWidth<=t.clientWidth));
      if(width===375) {
        const col=p.locator('#heard tr').first().locator('td').nth(3);
        assert.equal(await col.getAttribute('data-label'),'Via digi');
        assert.equal(await col.evaluate(t=>getComputedStyle(t,'::before').display),'block');
      }
      await p.fill('#search','mob');
      assert.equal(await p.locator('#heard tr').count(),1);
      await p.fill('#search','');
      await visit('system');
      assert(await p.locator('#rfTest').isEnabled());await capture('system');
      assert.match(await p.locator('#diag').innerText(),/Wi-Fi drops\s*2\s*Verified APRS-IS sessions\s*3/);
      await p.click('#stop');
      await p.locator('#mode').filter({hasText:'RX only'}).waitFor();
      assert.equal(stops,1);
      await visit('radio');
      await capture('radio');
      await p.click('#cal');
      await p.getByText(/Calibrating RX/).waitFor();
      assert(await p.locator('#auto').isDisabled());
      assert.equal(await p.inputValue('#noise'),'');
      state.noise=1280;
      state.learned=1;
      await p.getByText('1280 RMS · auto').waitFor();
      assert.equal(await p.inputValue('#noise'),'1280');
      assert(await p.locator('#auto').isEnabled());
      await p.getByText('Apply until restart',{exact:true}).click();
      await p.getByText('Audio settings applied.').waitFor();
      assert(tuned);
      p.once('dialog',d=>d.dismiss());
      await p.click('#start');
      assert.equal(started,0);
      p.once('dialog',d=>d.accept());
      await p.click('#start');
      await p.locator('#mode').filter({hasText:'Supervised TX'}).waitFor();
      assert.equal(started,1);
      assert(pings>0);
      assert(await p.getByText('Apply until restart',{exact:true}).isDisabled());
      await p.click('#stop');
      await p.locator('#mode').filter({hasText:'RX only'}).waitFor();
      assert.equal(stops,2);
      assert(await p.locator('#controls').isVisible() && await p.locator('#start').isVisible());
      const before=pings;
      p.once('dialog',d=>d.accept());
      await p.click('#auto');
      await p.getByText('Autonomous TX',{exact:true}).waitFor();
      await p.reload();
      await p.getByText('Autonomous TX',{exact:true}).waitFor();
      assert.equal(pings,before);
      assert.equal(stops,2);
      assert.match(await p.locator('#txHint').innerText(),/TX saved/);
      await visit('radio');
      p.once('dialog',d=>d.dismiss());
      await p.click('#rfTest');
      assert(!state.rfId);
      p.once('dialog',d=>d.accept());
      await p.click('#rfTest');
      await p.getByText(/RF test 0123ABCD.*Sent to AIOC/).waitFor();
      assert(await p.locator('#rfTest').isDisabled());
      assert(await p.evaluate(()=>document.documentElement.scrollWidth<=innerWidth));
      p.once('dialog',d=>d.accept());
      await visit('system');
      await p.click('#restart');
      await p.getByText(/Restarting the board/).waitFor();
      await p.reload();
      await p.getByText('TX pending',{exact:true}).waitFor();
      assert(await p.locator('#stop').isEnabled() && await p.locator('#cal').isDisabled());
      assert(await p.locator('#auto').isHidden());
      state.loud=4;
      state.noise=1280;
      state.learned=1;
      await p.click('#stop');
      await p.locator('#loud').waitFor();
      assert.equal(state.txSaved,0);
      assert(await p.locator('#auto').isDisabled());
      state.loud=0;
      state.txSaveError=1;
      await p.reload();
      await p.getByText('Check memory',{exact:true}).waitFor();
      assert(await p.locator('#loud').isHidden());
      assert(await p.locator('#stop').isEnabled() && await p.locator('#restart').isDisabled());
      state.txSaveError=0;
      await p.reload();
      await visit('inbox');await capture('messages');
      await p.click('#mail .entry:has-text("trail") button');
      assert.equal(await p.inputValue('#peer'),'YO0MOB-7');
      await p.fill('#body','Test {1');await p.click('#sendMail');assert(!sent.length);
      await p.fill('#body','Hello!');p.once('dialog',d=>d.accept());await p.click('#sendMail');
      await p.locator('#mailHint').filter({hasText:'Message accepted'}).waitFor();
      assert.equal(sent[0],'IS\nYO0MOB-7\nHello!');
      await p.click('#mail .entry:has-text("AB10") button');
      await p.locator('#mailHint').filter({hasText:'stopped'}).waitFor();
      assert.equal(sent[1],'CANCEL 9');
      assert.equal(tiles,0);
      await visit('geo');await p.waitForSelector('#map .leaflet-control-zoom');
      await p.waitForSelector('#map .leaflet-interactive');
      assert.equal(await p.evaluate(()=>L.version),'1.9.4');
      assert.equal(tiles,0);
      await capture('map');
      await p.check('#streets');
      await p.locator('#geoNote').filter({hasText:'Street map unavailable'}).waitFor();
      assert(tiles>=3);
      localTiles=true;
      await p.check('#streets');await p.waitForSelector('#map img.leaflet-tile-loaded');
      assert(await p.locator('#map .leaflet-control-attribution a[href*="openstreetmap.org"]').isVisible());
      await p.uncheck('#streets');
      await p.waitForSelector('#map .leaflet-tile-pane img',{state:'detached'});
      assert.equal(await p.locator('#places button').count(),7);
      await p.click('#places button:first-child');
      assert.equal(await p.locator('#location strong').textContent(),state.call);
      await p.click('#fit');await p.click('#places button[data-id="YO0MOB-7"]');
      assert.equal(await p.locator('#location strong').textContent(),'YO0MOB-7');
      assert.equal(await p.locator('#map .leaflet-overlay-pane path').count(),10);
      await p.evaluate(()=>{window.zoomed=new Promise(done=>geoMap.once('zoomend',()=>done(true)))});
      await p.click('#map .leaflet-control-zoom-in');
      await p.evaluate(()=>window.zoomed);
      await p.click('#fit');
      await p.waitForFunction(()=>{
        const box=document.querySelector('#map').getBoundingClientRect();
        const marks=[...document.querySelectorAll('#map path[fill-opacity="1"]')];
        return marks.length===7 && marks.every(node=>{
          const rect=node.getBoundingClientRect();
          return rect.width>5&&rect.x>=box.x&&rect.y>=box.y&&rect.right<=box.right&&rect.bottom<=box.bottom;
        });
      });
      console.log('PASS: fit control kept all map markers inside the visible area',width);
      await visit('overview');await p.waitForSelector('#graphs svg');
      assert.equal(await p.locator('#graphs svg').count(),1);
      await visit('packets');await p.waitForSelector('#raw code');
      assert.equal(await p.locator('#raw img').count(),0);
      await p.fill('#filter','no-match');
      assert.equal(await p.locator('#raw code').count(),0);
      await visit('system');
      await p.setInputFiles('#file',{name:'sample.bin',mimeType:'application/octet-stream',buffer:Buffer.alloc(4096)});
      p.once('dialog',d=>d.accept());await p.click('#update button');
      await p.locator('#msg').filter({hasText:'Request rejected'}).waitFor();assert.equal(updates,1);
      await visit('profile');await p.waitForSelector('#settings');
      if(secure)assert.equal(await p.inputValue('#psk'),'');
      else {
        assert.equal(await p.locator('#ssid,#psk').count(),0);
        assert.match(await p.innerText('#networkHelp'),/unencrypted/);
      }
      assert.equal(await p.locator('#code').count(),0);
      assert.equal(await p.inputValue('#station'),state.call);
      assert(await p.evaluate(()=>document.documentElement.scrollWidth<=innerWidth));
      if(process.env.PANEL_PREVIEW)await p.screenshot({path:path.join(process.env.PANEL_PREVIEW,'expanded-'+width+'.png'),fullPage:true});
      await p.fill('#lat','4560.00N');await p.click('#saveProfile');
      assert.match(await p.innerText('#saveHint'),/degrees/);assert(!saved.length);
      await p.click('#undo');await p.fill('#station','CALL');
      offline=true;await p.evaluate(()=>poll());await p.waitForSelector('#msg[data-stale]');
      assert(await p.isDisabled('#saveProfile'));
      offline=false;await p.evaluate(()=>poll());assert.equal(await p.inputValue('#station'),'CALL');
      await p.click('#saveProfile');
      assert.match(await p.innerText('#saveHint'),/callsign/);assert(!saved.length);
      await p.click('#undo');await p.fill('#minutes','5');await p.click('#saveProfile');assert(!saved.length);
      await p.fill('#host0','server.example');await p.fill('#station','YO0XYZ-10');
      await p.fill('#minutes','30');await p.selectOption('#kiss','2');await p.selectOption('#digi','3');await p.selectOption('#tlm','1');
      p.once('dialog',d=>d.accept());await p.click('#saveProfile');
      await p.getByText(/Profile received/).waitFor();
      const fields=saved[0].split('\n');
      assert.deepEqual(fields.slice(0,2),['','']);
      assert.equal(fields.length,16);assert.equal(fields[3],'');assert.equal(fields[2],'YO0XYZ-10');
      assert.equal(fields[8],'server.example');assert.deepEqual(fields.slice(12),['1','30','3','2']);
      assert.deepEqual(errors,[]);
      console.log('PASS: inbox, reply, cancel, escaped log, Leaflet 1.9.4, CSP, offline fallback, charts, automatic login and four switches',width);
      console.log('PASS: LAN panel, RX calibration, overload, supervised and saved TX, restart, pending stop, NVS error',width);
      state.call='';state.heard=[];state.is=0;state.audio=0;state.hid=0;
      const previousIdentity=profile.lat;profile.lat='';
      await p.goto(origin+'/#overview');
      await p.reload();await p.waitForSelector('#setup');await fit();
      await visit('geo');await p.waitForSelector('#map .leaflet-control-zoom');
      await p.getByText('No recent positions. Listening for a fix…').waitFor();
      state.call=profile.call;state.is=3;state.audio=state.hid=1;
      profile.lat=previousIdentity;state.heard=initialHeard;
      assert.deepEqual(errors,[]);
      await p.close();
    }
  }finally{await browser.close()}
})().catch(err=>{console.error(err);process.exitCode=1});
