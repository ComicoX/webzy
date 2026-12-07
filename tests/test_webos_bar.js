/* SPDX-License-Identifier: GPL-3.0-or-later */
'use strict';
const assert=require('assert'), fs=require('fs'), os=require('os'), path=require('path'), http=require('http');
const model=require('../launcher/app/model'), makeBridge=require('../launcher/helper/bridge'), makeServer=require('../launcher/helper/server');
const home=require('../launcher/helper/home');
const app='dev.webzy.launcher', root=fs.mkdtempSync(path.join(os.tmpdir(),'webzy-bar-'));
let time=1000;
function save(name,value){fs.writeFileSync(path.join(root,name),JSON.stringify(value),{mode:0o600});}
const snap={version:1,scope:'["server","profile"]',updated:time,continueWatching:[{id:'12',type:'movie',title:'Film',duration:100,offset:40,artwork:'abc.img',token:'not exported'}],recentlyAdded:[]};
function testManager(){
 const m=require('../launcher/helper/manager'), version='1.0.7', hash='a'.repeat(64);
 const files=['appinfo.json','index.html','bar.css','bar.js','model.js','config.js','icon.png','largeIcon.png','LICENSE'];
 const value={id:app,version,protocol:1,ipk:{file:'webzy-'+version+'-webos-launcher.ipk',sha256:hash},helper:{file:'webzy-'+version+'-webos-launcher-helper.json',sha256:hash},appFiles:Object.fromEntries(files.map(n=>[n,hash]))};
 assert.strictEqual(m.manifest(value,version),value);
 assert.throws(()=>m.manifest({...value,version:'1.0.8'},version),/identity/);
 assert.throws(()=>m.manifest({...value,ipk:{file:'../bad.ipk',sha256:hash}},version),/asset/);
 assert.throws(()=>m.manifest({...value,appFiles:{...value.appFiles,'../bad':hash}},version),/identity/);
 const bundle={protocol:1,version,files:Object.fromEntries(['bridge.js','server.js','home.js','lifecycle.js','service.js','boot.sh','manager.js','manager-boot.sh'].map(n=>[n,Buffer.from(n).toString('base64')]))};
 assert.strictEqual(m.decodeHelper(Buffer.from(JSON.stringify(bundle)),version)['bridge.js'].toString(),'bridge.js');
 assert.throws(()=>m.decodeHelper(Buffer.from(JSON.stringify({...bundle,files:{...bundle.files,'../../bad':'YQ=='}})),version),/bundle/);
 assert.throws(()=>m.decodeHelper(Buffer.from(JSON.stringify({...bundle,files:{...bundle.files,'bridge.js':'YQ'}})),version),/encoding/);
 assert(m.compare('1.10.0','1.9.9')>0);assert(m.compare('1.0.6','1.0.7')<0);
 const old={version:'1.0.7',official:false};assert(m.autoUpdate('1.0.7',old,true,true,''));assert(m.autoUpdate('1.0.8',old,true,true,''));assert(!m.autoUpdate('1.0.8',old,false,true,''));assert(!m.autoUpdate('1.0.8',old,true,false,''));assert(!m.autoUpdate('1.0.8',old,true,true,'1.0.8'));assert(!m.autoUpdate('1.0.6',old,true,true,''));assert(!m.autoUpdate('1.0.7',{version:'1.0.7',official:true},true,true,''));
 const done=JSON.stringify({id:app,statusValue:30,details:{state:'installed'}}), disconnect=JSON.stringify({returnValue:false,methodName:'install',errorCode:-1,errorText:'install has been disconnected.'});
 assert(m.installerEvent(done,false));assert(m.installerEvent(disconnect,true));assert.throws(()=>m.installerEvent(disconnect,false),/refused/);
 assert.throws(()=>m.installerEvent(JSON.stringify({returnValue:false,errorText:'failure'}),true),/refused/);
 assert(!m.installerEvent(JSON.stringify({id:'other.app',statusValue:30,details:{state:'installed'}}),false));
}
function testHome(){
 const file=path.join(root,'home-backup.json'), key='glasshouse.remoteKeys', chain='com.webos.surfacemanager.keyFilters';
 const old='com.tvweb.homebar';let config={home:old,keys:{guide:'io.github.comicox.webzy'},brightnessStep:10}, writes=0, compatible=true;
 function luna(uri,p){
   if(uri.endsWith('/getConfigs'))return {returnValue:true,configs:{[key]:JSON.parse(JSON.stringify(config)),[chain]:compatible?[{file:'/var/lib/tvweb/remotekeys-filter.js',handler:'handleGlasshouseKeys'}]:[]}};
   assert(uri.endsWith('/setConfigs'));config=JSON.parse(JSON.stringify(p.configs[key]));writes++;return {returnValue:true};
 }
 const route=home.makeRoute(file,luna,()=>true);
 compatible=false;assert.throws(()=>route.enable(),/filter/);assert.strictEqual(writes,0);compatible=true;
 config.home='com.webos.app.home';assert.throws(()=>route.enable(),/Select Glasshouse Bar/);assert.strictEqual(writes,0);
 config.home=old;route.enable();assert.strictEqual(config.home,app);assert.strictEqual(config.keys.guide,'io.github.comicox.webzy');assert.strictEqual(config.brightnessStep,10);assert.strictEqual(fs.statSync(file).mode&511,384);assert(route.stillEnabled());
 assert.throws(()=>route.enable());config.keys.red='new.app';route.restore();assert.strictEqual(config.home,old);assert.strictEqual(config.keys.red,'new.app');assert(!fs.existsSync(file));
 route.enable();config.home='com.webos.app.home';let count=writes;route.restore();assert.strictEqual(writes,count);assert.strictEqual(config.home,'com.webos.app.home');
 config.home=old;route.enable();home.makeRoute(file,luna,()=>false).restore();assert.strictEqual(config.home,old);
 const second=home.makeRoute(file,luna,()=>true);second.enable();assert(!route.stillEnabled());assert.strictEqual(route.restore(),false);assert(second.stillEnabled());second.restore();
 let launches=0;const state=home.session(()=>launches++);
 state.event({appId:'other.app',event:'launch'});assert.strictEqual(launches,0);
 state.event({appId:app,event:'launch'});state.event({appId:app,event:'relaunch'});state.event({appId:app,event:'foreground'});assert.strictEqual(launches,1);
 state.event({appId:app,event:'close'});state.event({appId:app,event:'launch'});assert.strictEqual(launches,2);
 state.closing();state.event({appId:app,event:'relaunch'});assert.strictEqual(launches,3);
 state.event({appId:app,event:'stop'});state.event({appId:app,event:'foreground'});assert.strictEqual(launches,3);
}
function testSubscription(){
 const EventEmitter=require('events'), PassThrough=require('stream').PassThrough;
 function fixture(){
   let proc=new EventEmitter(), messages=[], failures=[], killed=[];
   proc.stdin=new PassThrough();proc.stdout=new PassThrough();proc.stderr=new PassThrough();proc.exitCode=null;proc.signalCode=null;
   proc.kill=function(sig){killed.push(sig);proc.signalCode=sig;proc.emit('exit',null,sig);};
   const subscription=home.subscribe(r=>messages.push(r),m=>failures.push(m),(cmd,args,opts)=>{
     assert.strictEqual(cmd,'script');assert.strictEqual(args[0],'-qc');assert(args[1].includes('getAppLifeEvents'));assert.deepStrictEqual(opts.stdio,['pipe','pipe','pipe']);return proc;
   });
   return {proc,messages,failures,killed,subscription};
 }
 let f=fixture();
 assert(!f.proc.stdin.writableEnded&&!f.proc.stdin.destroyed);
 f.proc.stdout.write('{"returnValue":true,');assert.strictEqual(f.messages.length,0);
 f.proc.stdout.write('"subscribed":true}\r\n{"appId":"dev.webzy.launcher","event":"launch"}\r\n');
 assert.deepStrictEqual(f.messages,[{returnValue:true,subscribed:true},{appId:app,event:'launch'}]);
 assert(!f.proc.stdin.destroyed);f.subscription.close();f.subscription.close();assert(f.proc.stdin.destroyed);assert.deepStrictEqual(f.killed,['SIGTERM']);assert.strictEqual(f.failures.length,0);
 f=fixture();f.proc.stdout.write('{"returnValue":false}\r\n');assert.strictEqual(f.failures.length,1);assert(f.proc.stdin.destroyed);
 f=fixture();f.proc.stdout.write('not json\r\n');assert.strictEqual(f.failures.length,1);assert(f.proc.stdin.destroyed);
 f=fixture();f.proc.emit('exit',1,null);assert.strictEqual(f.failures.length,1);assert(f.proc.stdin.destroyed);
}
function testPersistentLease(){
 const d=fs.mkdtempSync(path.join(root,'service-'));
 fs.copyFileSync(path.join(__dirname,'../launcher/helper/service.js'),path.join(d,'service.js'));
 const service=require(path.join(d,'service.js')), enabled=path.join(d,'service-enabled'), record=path.join(d,'service.json');
 assert.throws(()=>service.claim(),/disabled/);
 fs.writeFileSync(enabled,'',{mode:0o600});
 const lease=service.claim(), r=JSON.parse(fs.readFileSync(record,'utf8'));
 assert.strictEqual(r.pid,process.pid);assert(service.alive(r));assert(!service.alive(Object.assign({},r,{start:'0'})));assert(!service.alive(Object.assign({},r,{boot:'other'})));
 assert.throws(()=>service.claim(),/EEXIST/);lease.ready();assert.strictEqual(fs.readFileSync(path.join(d,'service-ready'),'utf8'),String(process.pid));
 service.disarm();assert(!service.isEnabled());lease.release();assert(!fs.existsSync(record));assert(!fs.existsSync(path.join(d,'service-ready')));
}
function testLifecycle(){
 const controller=require('../launcher/helper/lifecycle').controller;
 const W='io.github.comicox.webzy',B='dev.webzy.launcher',H='com.webos.app.home',A='netflix',HD='com.webos.app.hdmi1';
 let tv=true, power=true, selected=true, fg=W, overlay=false, suspended=0, restores=0, next=0, timers=new Map();
 const make=()=>controller({dedicated:()=>tv,powerActive:()=>power,selected:()=>selected,foreground:()=>fg,overlayOpen:()=>overlay,
   suspend:()=>{suspended++;tv=false;},restore:()=>{restores++;return true;},warn:()=>{},delay:(fn)=>{timers.set(++next,fn);return next;},cancel:id=>timers.delete(id)});
 function flush(){const current=[...timers.values()];timers.clear();current.forEach(fn=>fn());}
 function card(c,id){fg=id;c.event({event:'foreground',appId:id,windowType:'_WEBOS_WINDOW_TYPE_CARD'});}
 function exit(c,id){c.event({event:'close',appId:id});}
 let c=make();c.observe();card(c,W);c.event({appId:B,event:'foreground',windowType:'_WEBOS_WINDOW_TYPE_OVERLAY'});exit(c,B);flush();assert.strictEqual(suspended,0);assert.strictEqual(restores,0);
 card(c,A);assert.strictEqual(suspended,1);fg=H;exit(c,A);overlay=true;flush();assert.strictEqual(restores,0);overlay=false;flush();assert.strictEqual(restores,1);
 tv=true;c=make();c.observe();card(c,W);card(c,A);fg=H;exit(c,A);selected=false;flush();assert.strictEqual(restores,1);selected=true;
 tv=true;c=make();c.observe();card(c,W);card(c,HD);exit(c,HD);fg=H;flush();assert.strictEqual(restores,1);
 tv=true;c=make();c.observe();card(c,W);card(c,A);fg=H;exit(c,A);power=false;flush();assert.strictEqual(restores,1);power=true;
 tv=true;c=make();c.observe();card(c,W);card(c,A);exit(c,A);card(c,'youtube');flush();assert.strictEqual(restores,1);exit(c,'youtube');fg=H;flush();assert.strictEqual(restores,2);
 tv=true;c=make();c.observe();card(c,W);c.selection('browse');tv=false;card(c,W);exit(c,W);fg=H;flush();assert.strictEqual(restores,3);
 tv=true;c=make();c.observe();card(c,W);c.power({state:'Active',onOff:'on'});flush();assert.strictEqual(restores,3);c.power({state:'Active',onOff:'off'});c.power({state:'Active Standby',onOff:'off'});c.power({state:'Active',onOff:'on'});fg=W;flush();assert.strictEqual(restores,4);c.stop();
 // A launcher departure captures TV before SAM can suspend the native process;
 // foreground readback handles omitted CARD and close events.
 tv=true;fg=W;c=make();c.observe();c.departure(A);tv=false;
 fg=A;c.event({event:'launch',appId:A});c.observe();fg=H;c.observe();selected='none';flush();assert.strictEqual(restores,5);selected=true;
 // No spontaneous return when only opening/closing Home overlay, even if a
 // card did not publish a lifecycle event.
 tv=true;fg=W;c=make();c.observe();overlay=true;fg=H;c.observe();flush();assert.strictEqual(restores,5);overlay=false;fg=W;c.observe();flush();assert.strictEqual(restores,5);
 // Missing window type is accepted only with matching foreground readback.
 fg=A;c.event({event:'foreground',appId:A});fg=H;c.event({event:'foreground',appId:H});flush();assert.strictEqual(restores,6);
 // Do not restore if the registered input was explicitly replaced.
 tv=true;fg=W;c=make();c.observe();card(c,A);fg=H;c.observe();selected=false;flush();assert.strictEqual(restores,6);selected=true;
 c.stop();
}
async function testLiveReplacement(){
 const m=require('../launcher/helper/manager');let calls=[], ready=true, setup=false;
 const ops={serviceReady:()=>ready,configured:()=>setup,register:async()=>{calls.push('register');},unregister:async()=>{calls.push('unregister');},setPreference:on=>calls.push('preference:'+on),mode:on=>calls.push('mode:'+on)};
 await assert.rejects(m.changeLiveReplacement(true,ops),/verified private Live TV setup/);assert.deepStrictEqual(calls,[]);
 ready=false;await assert.rejects(m.changeLiveReplacement(true,ops),/Enable Webzy Launcher/);assert.deepStrictEqual(calls,[]);
 await m.changeLiveReplacement(false,ops);assert.deepStrictEqual(calls,['preference:false','mode:false','unregister']);
 calls=[];ready=true;setup=true;await m.changeLiveReplacement(true,ops);assert.deepStrictEqual(calls,['register','preference:true','mode:true']);
 calls=[];await assert.rejects(m.changeLiveReplacement(true,{...ops,register:async()=>{throw Error('EIM failure');}}),/EIM failure/);assert.deepStrictEqual(calls,[]);
 calls=[];await assert.rejects(m.changeLiveReplacement(false,{...ops,unregister:async()=>{throw Error('EIM failure');}}),/EIM failure/);assert.deepStrictEqual(calls,['preference:false','mode:false']);
}
async function main(){
 testManager();await testLiveReplacement();
 testPersistentLease();
 testLifecycle();
 testHome();
 testSubscription();
 const cat=model.catalogue({apps:[{id:'a',title:'A',icon:'/icons/a.png'},{id:'b',title:'B'},{id:'io.github.comicox.webzy'},{id:'hidden'}],order:{app:['b','hidden','a','io.github.comicox.webzy']},layout:{hidden:{app:['hidden']}}},'http://localhost:8080');
 assert.deepStrictEqual(cat.map(i=>i.name),['Webzy','B','A']);
 assert.deepStrictEqual(model.catalogue(null,'http://localhost:8080',true).map(i=>i.name),['Live TV','Webzy']);
 const media=model.media(snap,'continueWatching');assert.strictEqual(media[0].progress,.4);assert.strictEqual(media[0].scope,snap.scope);
 const rows=[cat,media,[]];assert.deepStrictEqual(model.move(0,3,1,0,rows),{row:1,focus:0});assert.deepStrictEqual(model.move(1,0,1,0,rows),{row:2,focus:0});assert.deepStrictEqual(model.move(2,0,1,1,rows),{row:2,focus:0});
 save('glasshouse-home.json',snap);fs.mkdirSync(path.join(root,'artwork-cache'),{mode:0o700});
 fs.writeFileSync(path.join(root,'artwork-cache','abc.img'),Buffer.from([255,216,255,1]),{mode:0o600});
 const dispatch=makeBridge(root,()=>time), call=(method,p={})=>dispatch(app,method,p);
 assert.strictEqual(dispatch('other','snapshot',{}).returnValue,false);
 const provider=makeBridge.mediaProvider(root);assert.strictEqual(provider.protocol,1);
 assert.strictEqual(provider.snapshot().continueWatching[0].id,'12');assert.strictEqual(provider.snapshot().continueWatching[0].token,undefined);
 assert.strictEqual(provider.snapshot().liveReplacement,undefined);assert.strictEqual(provider.artwork(snap.scope,'abc.img').mime,'image/jpeg');
 assert.strictEqual(provider.open(snap.scope,'999').returnValue,false);assert.strictEqual(provider.restore,undefined);
 assert.strictEqual(call('snapshot').continueWatching[0].token,undefined);
 assert.strictEqual(call('artwork',{scope:snap.scope,key:'abc.img'}).mime,'image/jpeg');
 const legacyArt=path.join(root,'artwork-cache','abc.img');
 fs.chmodSync(legacyArt,0o644);assert.strictEqual(call('artwork',{scope:snap.scope,key:'abc.img'}).mime,'image/jpeg');
 fs.chmodSync(legacyArt,0o664);assert.strictEqual(call('artwork',{scope:snap.scope,key:'abc.img'}).mime,'image/jpeg');assert.strictEqual(fs.statSync(legacyArt).mode&511,0o600);
 fs.chmodSync(path.join(root,'glasshouse-home.json'),0o644);assert.strictEqual(call('snapshot').returnValue,false);fs.chmodSync(path.join(root,'glasshouse-home.json'),0o600);
 fs.linkSync(legacyArt,path.join(root,'alias.img'));assert.strictEqual(call('artwork',{scope:snap.scope,key:'abc.img'}).returnValue,false);fs.unlinkSync(path.join(root,'alias.img'));
 fs.writeFileSync(legacyArt,'');assert.match(call('artwork',{scope:snap.scope,key:'abc.img'}).errorText,/size/);
 fs.writeFileSync(legacyArt,Buffer.from([255,216,255,1]));
 assert.strictEqual(call('artwork',{scope:snap.scope,key:'../auth.json'}).returnValue,false);
 assert.strictEqual(call('artwork',{scope:'other',key:'abc.img'}).returnValue,false);
 const art=path.join(root,'artwork-cache','abc.img');
 const bigWebp=Buffer.alloc(1024*1024);bigWebp.write('RIFF',0);bigWebp.write('WEBP',8);fs.writeFileSync(art,bigWebp);assert.strictEqual(call('artwork',{scope:snap.scope,key:'abc.img'}).mime,'image/webp');
 fs.unlinkSync(art);fs.symlinkSync(path.join(root,'glasshouse-home.json'),art);assert.strictEqual(call('artwork',{scope:snap.scope,key:'abc.img'}).returnValue,false);fs.unlinkSync(art);fs.writeFileSync(art,bigWebp,{mode:0o600});
 save('glasshouse-status.json',{version:1,ready:true,scope:'other'});assert.strictEqual(call('snapshot').scope,'');assert.strictEqual(call('queue',{action:'open',scope:snap.scope,id:'12'}).returnValue,false);
 fs.unlinkSync(path.join(root,'glasshouse-status.json'));
 assert.strictEqual(call('queue',{action:'open',scope:snap.scope,id:'999'}).returnValue,false);
 assert.strictEqual(call('queue',{action:'shell'}).returnValue,false);
 assert.strictEqual(call('queue',{action:'open',scope:snap.scope,id:'12'}).returnValue,true);
 const cmd=path.join(root,'glasshouse-command.json'), raw=fs.readFileSync(cmd,'utf8');assert.strictEqual(JSON.parse(raw).id,'12');assert.strictEqual(fs.statSync(cmd).mode&511,0o600);
 assert.strictEqual(call('queue',{action:'browse'}).returnValue,false);assert.strictEqual(fs.readFileSync(cmd,'utf8'),raw);
 time+=46;assert.strictEqual(call('queue',{action:'browse'}).returnValue,true);assert.strictEqual(JSON.parse(fs.readFileSync(cmd,'utf8')).action,'browse');
 fs.unlinkSync(cmd);const cap='1'.repeat(64), departures=[], server=makeServer(dispatch,cap,null,null,id=>departures.push(id));
 await new Promise(resolve=>server.listen(0,'127.0.0.1',resolve));
 assert.strictEqual(server.address().address,'127.0.0.1');
 function request(headers={},method='POST',url='/snapshot',body='{}'){return new Promise((resolve,reject)=>{let r=http.request({hostname:'127.0.0.1',port:server.address().port,path:url,method,headers:Object.assign({'Content-Type':'application/json','Authorization':'Bearer '+cap,'Origin':'null','Content-Length':Buffer.byteLength(body)},headers)},res=>{let text='';res.on('data',d=>text+=d);res.on('end',()=>resolve({status:res.statusCode,data:JSON.parse(text)}));});r.on('error',reject);r.end(body);});}
 try{
 assert.strictEqual((await request()).data.scope,snap.scope);
 assert.strictEqual((await request({},'POST','/depart',JSON.stringify({id:'netflix'}))).status,200);assert.deepStrictEqual(departures,['netflix']);
 assert.strictEqual((await request({Authorization:'Bearer nope'},'POST','/depart',JSON.stringify({id:'youtube'}))).status,403);
 assert.strictEqual((await request({},'POST','/depart',JSON.stringify({id:'../bad'}))).status,400);assert.deepStrictEqual(departures,['netflix']);
 const grant=await request({},'POST','/artwork',JSON.stringify({scope:snap.scope,key:'abc.img'}));
 assert.strictEqual(grant.data.returnValue,true);assert(/^[0-9a-f]{32}$/.test(grant.data.ticket));
 function image(ticket,headers={}){return new Promise((resolve,reject)=>{http.get({hostname:'127.0.0.1',port:server.address().port,path:'/image/'+ticket,headers},res=>{const chunks=[];res.on('data',b=>chunks.push(b));res.on('end',()=>resolve({status:res.statusCode,type:res.headers['content-type'],body:Buffer.concat(chunks)}));}).on('error',reject);});}
 const binary=await image(grant.data.ticket);assert.strictEqual(binary.status,200);assert.strictEqual(binary.type,'image/webp');assert(binary.body.equals(bigWebp));
 assert.strictEqual((await image(grant.data.ticket)).status,403);
 assert.strictEqual((await image('0'.repeat(32))).status,403);
 const stale=await request({},'POST','/artwork',JSON.stringify({scope:snap.scope,key:'abc.img'}));
 save('glasshouse-status.json',{version:1,ready:true,scope:'other'});assert.strictEqual((await image(stale.data.ticket)).status,404);fs.unlinkSync(path.join(root,'glasshouse-status.json'));
 assert.strictEqual(dispatch.diagnostics().rows.continueWatching.readable,1);
 assert.strictEqual(call('queue',{action:'suspendLive'}).returnValue,false);
 assert(!dispatch.restore());
 save('launcher-live-setup.json',{scope:snap.scope,account:'account',available:true});
 assert(!dispatch.liveEnabled());fs.writeFileSync(path.join(root,'launcher-mode'),'on',{mode:0o600});
 assert(dispatch.liveEnabled());assert(call('snapshot').liveReplacement);
 fs.writeFileSync(path.join(root,'launcher-mode'),'off');assert(!dispatch.liveEnabled());assert(!dispatch.restore());
 fs.writeFileSync(path.join(root,'launcher-mode'),'on');
 assert(dispatch.suspend());assert(dispatch.restore());assert.strictEqual(JSON.parse(fs.readFileSync(cmd,'utf8')).action,'liveService');fs.unlinkSync(cmd);
 assert.strictEqual((await request({Authorization:'Bearer nope'})).status,403);
 assert.strictEqual((await request({Origin:'https://example.com'})).status,403);
 assert.strictEqual((await request({Host:'example.com'})).status,403);
 assert.strictEqual((await request({},'GET')).status,403);
 assert.strictEqual((await request({},'POST','/auth')).status,404);
 assert.strictEqual((await request({},'POST','/snapshot','x'.repeat(4097))).status,413);
 }finally{server.stop();}
}
main().catch(e=>{console.error(e);process.exitCode=1;}).finally(()=>fs.rmSync(root,{recursive:true,force:true}));
