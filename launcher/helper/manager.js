/* SPDX-License-Identifier: GPL-3.0-or-later */
'use strict';
// One-time SSH-installed root trust anchor. No network listener, no arbitrary
// commands/paths/URLs from the app. Only exact official release assets, checked
// independently over HTTPS before any installed helper is stopped or replaced.
var fs=require('fs'), path=require('path'), cp=require('child_process'), crypto=require('crypto'), https=require('https');
var dir=__dirname, config='/media/developer/temp/io.github.comicox.webzy-config';
var native='/media/developer/apps/usr/palm/applications/io.github.comicox.webzy', bar='/media/developer/apps/usr/palm/applications/dev.webzy.launcher';
var id='dev.webzy.launcher', hook='/var/lib/webosbrew/init.d/94-webzy-launcher-manager';
var record=path.join(dir,'manager.json'), stateFile=path.join(dir,'manager-state.json'), ready=path.join(dir,'manager-ready');
var serviceFiles=['bridge.js','server.js','home.js','lifecycle.js','service.js','boot.sh'];
var managerFiles=['manager.js','manager-boot.sh'], helpers=serviceFiles.concat(managerFiles);
var resultFile=path.join(dir,'manager-result.json');
var appFiles=['appinfo.json','index.html','bar.css','bar.js','model.js','config.js','icon.png','largeIcon.png','LICENSE'];
var versionPattern=/^(0|[1-9][0-9]{0,8})\.(0|[1-9][0-9]{0,8})\.(0|[1-9][0-9]{0,8})$/;
var hashPattern=/^[0-9a-f]{64}$/;
var boot=fs.readFileSync('/proc/sys/kernel/random/boot_id','utf8').trim();
function sha(b){return crypto.createHash('sha256').update(b).digest('hex');}
function validVersion(v){return typeof v==='string'&&versionPattern.test(v);}
function compare(a,b){var x=a.split('.').map(Number), y=b.split('.').map(Number);for(var i=0;i<3;i++){if(x[i]!==y[i])return x[i]-y[i];}return 0;}
function exactKeys(obj, keys){return !!obj&&typeof obj==='object'&&!Array.isArray(obj)&&Object.keys(obj).length===keys.length&&Object.keys(obj).sort().join('\n')===keys.slice().sort().join('\n');}
function manifest(m,v){
    if(!validVersion(v)||!m||m.id!==id||m.version!==v||m.protocol!==1||!exactKeys(m.appFiles,appFiles))throw new Error('Launcher release manifest identity or compatibility mismatch.');
    [['ipk','.ipk'],['helper','-helper.json']].forEach(function(pair){var p=m[pair[0]];if(!p||p.file!=='webzy-'+v+'-webos-launcher'+pair[1]||!hashPattern.test(p.sha256))throw new Error('Invalid launcher release asset.');});
    appFiles.forEach(function(n){if(typeof m.appFiles[n]!=='string'||!hashPattern.test(m.appFiles[n]))throw new Error('Invalid launcher file checksum.');});
    return m;
}
function decodeHelper(raw,v){var h=JSON.parse(raw.toString('utf8'));if(h.protocol!==1||h.version!==v||!exactKeys(h.files,helpers))throw new Error('Incompatible launcher helper bundle.');var out={};helpers.forEach(function(n){var s=h.files[n];if(typeof s!=='string'||s.length>512*1024||! /^[A-Za-z0-9+/]+={0,2}$/.test(s))throw new Error('Invalid helper file.');var b=Buffer.from(s,'base64');if(!b.length||b.toString('base64')!==s)throw new Error('Invalid helper encoding.');out[n]=b;});return out;}
function download(url,limit,redirects){return new Promise(function(resolve,reject){
    var parsed=require('url').parse(url), hosts=['github.com','release-assets.githubusercontent.com','objects.githubusercontent.com','github-releases.githubusercontent.com'];
    if(parsed.protocol!=='https:'||parsed.auth||parsed.port||hosts.indexOf(parsed.hostname)<0||redirects>5){reject(new Error('Untrusted release redirect.'));return;}
    var done=false, timer, req;function finish(err,b){if(done)return;done=true;clearTimeout(timer);if(err)reject(err);else resolve(b);}
    req=https.get(url,{rejectUnauthorized:true,headers:{'User-Agent':'Webzy launcher manager','Accept':'application/octet-stream'}},function(res){
        if([301,302,303,307,308].indexOf(res.statusCode)>=0&&res.headers.location){res.destroy();download(require('url').resolve(url,res.headers.location),limit,redirects+1).then(function(b){finish(null,b);},finish);return;}
        if(res.statusCode!==200){res.destroy();finish(new Error('Launcher release asset unavailable (HTTP '+res.statusCode+').'));return;}
        if(Number(res.headers['content-length']||0)>limit){res.destroy();finish(new Error('Launcher download exceeds limit.'));return;}
        var chunks=[], length=0;res.on('data',function(b){length+=b.length;if(length>limit){res.destroy();finish(new Error('Launcher download exceeds limit.'));}else chunks.push(b);});
        res.on('end',function(){finish(null,Buffer.concat(chunks));});res.on('error',function(){finish(new Error('Launcher release download interrupted.'));});
    });
    req.on('error',function(){finish(new Error('HTTPS release download failed; check connectivity and TV trust store.'));});
    timer=setTimeout(function(){req.destroy();finish(new Error('Launcher release download timed out.'));},45000);
});}
function remove(f){try{fs.unlinkSync(f);}catch(e){if(e.code!=='ENOENT')throw e;}}
function rootDir(){var s=fs.lstatSync(dir);if(process.getuid()!==0||!s.isDirectory()||s.uid!==0||(s.mode&511)!==448)throw new Error('Launcher manager requires its private root-owned directory.');}
function atomic(file,data,mode,owner){var t=file+'.'+crypto.randomBytes(12).toString('hex'), fd=fs.openSync(t,'wx',mode);try{fs.writeFileSync(fd,data);if(owner)fs.fchownSync(fd,owner.uid,owner.gid);fs.fchmodSync(fd,mode);fs.closeSync(fd);fd=-1;fs.renameSync(t,file);}finally{if(fd>=0)fs.closeSync(fd);remove(t);}}
function privateConfig(fn){var fd;try{fd=fs.openSync(config,fs.constants.O_RDONLY|fs.constants.O_DIRECTORY|fs.constants.O_NOFOLLOW);var st=fs.fstatSync(fd);if(!st.isDirectory()||(st.mode&511)!==448)throw new Error('Native private configuration unavailable.');return fn('/proc/self/fd/'+fd,st);}catch(e){if(e.code==='ENOENT')return null;throw e;}finally{if(fd!==undefined)fs.closeSync(fd);}}
function readRequest(){return privateConfig(function(d,owner){var f=path.join(d,'launcher-manager-request.json'), fd;try{fd=fs.openSync(f,fs.constants.O_RDONLY|fs.constants.O_NOFOLLOW|fs.constants.O_NONBLOCK);var s=fs.fstatSync(fd);if(!s.isFile()||s.uid!==owner.uid||s.nlink!==1||(s.mode&511)!==384||s.size<1||s.size>2048)return null;var b=Buffer.alloc(s.size+1), n=fs.readSync(fd,b,0,b.length,0);if(n!==s.size)return null;var r=JSON.parse(b.slice(0,n).toString('utf8'));if(!r||r.protocol!==1||typeof r.id!=='string'||! /^[0-9a-f]{32}$/.test(r.id)||!Number.isInteger(r.expires)||r.expires<Date.now()/1000||r.expires>Date.now()/1000+120||['install','enable','disable','update','live-enable','live-disable'].indexOf(r.action)<0)return null;return r;}catch(e){return null;}finally{if(fd!==undefined){fs.closeSync(fd);remove(f);}}});}
function getState(){try{var s=JSON.parse(fs.readFileSync(stateFile,'utf8'));if(!validVersion(s.version)||typeof s.official!=='boolean')throw new Error('Invalid installed launcher record.');return s;}catch(e){if(e.code==='ENOENT')return null;throw e;}}
function setState(v,official){atomic(stateFile,JSON.stringify({version:v,official:official}),384);}
function enabled(){return fs.existsSync(path.join(dir,'service-enabled'));}
function serviceReady(){try{var r=JSON.parse(fs.readFileSync(path.join(dir,'service.json'),'utf8'));return enabled()&&alive(r)&&fs.readFileSync(path.join(dir,'service-ready'),'utf8')===String(r.pid);}catch(e){return false;}}
function autoUpdate(v,old,on,official,attempted){return !!(validVersion(v)&&old&&on&&official&&(compare(v,old.version)>0||(v===old.version&&!old.official))&&attempted!==v);}
function installed(){try{var a=JSON.parse(fs.readFileSync(path.join(bar,'appinfo.json'),'utf8'));return a.id===id&&validVersion(a.version)&&helpers.every(function(n){return fs.existsSync(path.join(dir,n));})?a.version:'';}catch(e){return '';}}
function nativeVersion(){try{var a=JSON.parse(fs.readFileSync(path.join(native,'appinfo.json'),'utf8'));return a.id==='io.github.comicox.webzy'&&a.supportGIP===true&&validVersion(a.version)?a.version:'';}catch(e){return '';}}
var executableStamp='', officialMain=false;
function nativeOfficial(v){try{var file=path.join(native,'webzy'), s=fs.statSync(file), stamp=[s.ino,s.size,s.mtimeMs,v].join(':');if(stamp===executableStamp)return officialMain;executableStamp=stamp;officialMain=false;if(!s.isFile()||s.size>128*1024*1024)return false;var fd=fs.openSync(file,'r'), mark=Buffer.from('WEBZY_BUILD_ID='+v+';'), buf=Buffer.alloc(64*1024+mark.length), tail=0;try{for(;;){var n=fs.readSync(fd,buf,tail,64*1024,null);if(!n)break;var part=buf.slice(0,tail+n);if(part.indexOf(mark)>=0){officialMain=true;break;}tail=Math.min(mark.length-1,part.length);part.copy(buf,0,part.length-tail);}}finally{fs.closeSync(fd);}return officialMain;}catch(e){return false;}}
function run(file,args,ms){return new Promise(function(resolve,reject){cp.execFile(file,args,{timeout:ms,killSignal:'SIGKILL',maxBuffer:256*1024,encoding:'utf8'},function(e,stdout){if(e)reject(new Error('Launcher operation failed: '+path.basename(file)+'.'));else resolve(stdout);});});}
async function luna(uri,p){var s=await run('/usr/bin/luna-send',['-n','1','-w','5000',uri,JSON.stringify(p)],8000);var r=JSON.parse(s);if(!r||r.returnValue!==true)throw new Error('TV rejected launcher request.');return r;}
async function register(){var r=await luna('luna://com.webos.service.eim/getAllInputStatus',{});if(!Array.isArray(r.devices))throw new Error('TV input list unavailable.');if(!r.devices.some(function(d){return d.id==='MVPD_IP-io.github.comicox.webzy'&&d.appId==='io.github.comicox.webzy';}))await luna('luna://com.webos.service.eim/addDevice',{appId:'io.github.comicox.webzy',pigImage:'',mvpdIcon:'',type:'MVPD_IP',showPopup:false,label:'Webzy',description:'Webzy network media'});}
var preferenceFile=path.join(dir,'live-tv-preference');
function preference(){try{return fs.readFileSync(preferenceFile,'utf8')==='on';}catch(e){if(e.code!=='ENOENT')throw e;
    var old=enabled()&&fs.existsSync(path.join(native,'live-service.enabled'));atomic(preferenceFile,old?'on':'off',384);return old;}}
function setPreference(on){atomic(preferenceFile,on?'on':'off',384);}
function configured(){try{return require('./bridge')(config).liveConfigured();}catch(e){return false;}}
async function unregister(){var r=await luna('luna://com.webos.service.eim/getAllInputStatus',{});if(!Array.isArray(r.devices))throw new Error('TV input list unavailable.');if(r.devices.some(function(d){return d.id==='MVPD_IP-io.github.comicox.webzy'&&d.appId==='io.github.comicox.webzy';}))await luna('luna://com.webos.service.eim/deleteDevice',{appId:'io.github.comicox.webzy'});}
function mode(on){
    // The configuration flag survives a native IPK replacement. The installed
    // marker is a fallback for a fresh configuration, never a root command.
    privateConfig(function(d,owner){atomic(path.join(d,'launcher-mode'),on?'on':'off',384,owner);});
    var fd;try{fd=fs.openSync(native,fs.constants.O_RDONLY|fs.constants.O_DIRECTORY|fs.constants.O_NOFOLLOW);var marker='/proc/self/fd/'+fd+'/live-service.enabled';if(on)atomic(marker,'enabled\n',420);else remove(marker);}catch(e){if(e.code!=='ENOENT')throw e;}finally{if(fd!==undefined)fs.closeSync(fd);}
}
async function syncMode(routeReady){
    var on=routeReady&&preference()&&configured();
    // Disable native auto-tune before removing its input; enable only after EIM acknowledges.
    if(on){await register();mode(true);}else{mode(false);await unregister();}
}
// The UI validates the current Plex scope, and the manager still checks the
// private native setup record before privileged registration. Off never depends
// on DVR discovery or service readiness.
async function changeLiveReplacement(on,ops){
    ops=ops||{serviceReady:serviceReady,configured:configured,register:register,unregister:unregister,setPreference:setPreference,mode:mode};
    if(on){
        if(!ops.serviceReady())throw new Error('Enable Webzy Launcher before enabling Live TV replacement.');
        if(!ops.configured())throw new Error('Launcher could not read the verified private Live TV setup. Open full Webzy and retry; check launcher-service-status if it persists.');
        await ops.register();ops.setPreference(true);ops.mode(true);
    }else{ops.setPreference(false);ops.mode(false);await ops.unregister();}
}
async function service(action){try{await run(process.execPath,[path.join(dir,'service.js'),action],60000);}catch(e){throw new Error('Launcher service '+action+' failed. Select Glasshouse Bar and inspect launcher-service-status.');}}
function installerEvent(line,complete){var s=line.trim();if(s[0]!=='{')return complete;var j=JSON.parse(s);if(j.returnValue===false){if(complete&&j.methodName==='install'&&j.errorCode===-1&&j.errorText==='install has been disconnected.')return true;throw new Error('Launcher IPK installation refused.');}if(j.status==='FAILED'||j.status==='failed'||(j.details&&['failed','install failed','installation failed'].indexOf(j.details.state)>=0))throw new Error('Launcher IPK installation failed.');return complete||(j.id===id&&j.statusValue===30&&j.details&&j.details.state==='installed');}
function installIpk(file){return new Promise(function(resolve,reject){
    // The path is generated by mkdtemp in our own directory; no request fields enter the shell.
    var request=JSON.stringify({id:id,ipkUrl:file,subscribe:true});var command="/usr/bin/luna-send -i -a com.webos.appInstallService luna://com.webos.appInstallService/dev/install '"+request+"'";
    var script=fs.existsSync('/usr/bin/script')?'/usr/bin/script':'/bin/script';
    var p=cp.spawn(script,['-qc',command,'/dev/null'],{stdio:['pipe','pipe','ignore']});var text='', total=0, complete=false, ended=false, timer;
    function done(e){if(ended)return;ended=true;clearTimeout(timer);try{p.kill('SIGTERM');}catch(ignored){}if(e)reject(e);else resolve();}
    p.on('error',function(){done(new Error('TV IPK installer unavailable.'));});p.stdout.on('data',function(b){if(ended)return;total+=b.length;if(total>256*1024){done(new Error('Installer response limit exceeded.'));return;}text+=b.toString('utf8');var i;try{while((i=text.indexOf('\n'))>=0){complete=installerEvent(text.slice(0,i),complete);text=text.slice(i+1);}}catch(e){done(e);}});
    p.on('exit',function(){try{if(text.trim())complete=installerEvent(text,complete);done(complete?null:new Error('Launcher IPK completion not confirmed.'));}catch(e){done(e);}});
    timer=setTimeout(function(){done(complete?null:new Error('Launcher IPK installation timed out.'));},45000);
});}
async function installRelease(v,turnOn){
    if(!validVersion(v))throw new Error('Installed native Webzy version unavailable.');
    preference();var old=getState(), existing=installed();if((old&&compare(v,old.version)<0)||(existing&&compare(v,existing)<0))throw new Error('Launcher downgrade refused; use terminal recovery.');
    var base='https://github.com/ComicoX/webzy/releases/download/v'+v+'/', m=manifest(JSON.parse((await download(base+id+'-'+v+'.manifest.json',65536,0)).toString('utf8')),v);
    var ipk=await download(base+m.ipk.file,8*1024*1024,0), raw=await download(base+m.helper.file,2*1024*1024,0);
    if(sha(ipk)!==m.ipk.sha256||sha(raw)!==m.helper.sha256||ipk.slice(0,8).toString()!=='!<arch>\n')throw new Error('Launcher release checksum mismatch.');
    var files=decodeHelper(raw,v), stage=fs.mkdtempSync(path.join(dir,'release-'));
    try{
        fs.writeFileSync(path.join(stage,'launcher.ipk'),ipk,{mode:384});
        // appInstallService reads the same developer temp location used by the native updater.
        var installDir=fs.mkdtempSync('/media/developer/temp/webzy-launcher-');
        try{
            var packagePath=path.join(installDir,'launcher.ipk');fs.writeFileSync(packagePath,ipk,{mode:384});
            for(var i=0;i<helpers.length;i++){var n=helpers[i];fs.writeFileSync(path.join(stage,n),files[n],{mode:n.endsWith('.sh')?448:384});if(n.endsWith('.js'))await run(process.execPath,['--check',path.join(stage,n)],5000);}
            if(nativeVersion()!==v)throw new Error('Native Webzy changed during launcher download. Retry.');
            if(enabled()||fs.existsSync(path.join(dir,'service.json'))){await service('disable');mode(false);}
            if(fs.existsSync(path.join(dir,'home-backup.json')))throw new Error('Restore the temporary Home session before installing.');
            await luna('luna://com.webos.applicationManager/closeByAppId',{id:id}).catch(function(){});
            await installIpk(packagePath);
            appFiles.forEach(function(n){var f=path.join(bar,n), s=fs.lstatSync(f);if(!s.isFile()||s.size>8*1024*1024||sha(fs.readFileSync(f))!==m.appFiles[n])throw new Error('Installed launcher file verification failed.');});
            var app=JSON.parse(fs.readFileSync(path.join(bar,'appinfo.json'),'utf8'));if(app.id!==id||app.version!==v)throw new Error('Installed launcher version mismatch.');
            serviceFiles.forEach(function(n){fs.renameSync(path.join(stage,n),path.join(dir,n));});
            setState(v,true);
            if(turnOn){await service('enable');await syncMode(serviceReady());}else await syncMode(false);
            // Replace the bootstrap only from the same verified release. It
            // remains compatible with protocol 1 and restarts after publishing
            // the completed request. The old process never executes app data.
            var restart=managerFiles.some(function(n){return !fs.readFileSync(path.join(dir,n)).equals(files[n]);});
            if(restart)managerFiles.forEach(function(n){fs.renameSync(path.join(stage,n),path.join(dir,n));});
            return restart;
        }finally{remove(path.join(installDir,'launcher.ipk'));fs.rmdirSync(installDir);}
    }finally{helpers.concat(['launcher.ipk']).forEach(function(n){remove(path.join(stage,n));});fs.rmdirSync(stage);}
}
function identity(pid){if(!Number.isInteger(pid)||pid<=1)return '';try{var s=fs.readFileSync('/proc/'+pid+'/stat','utf8'), f=s.slice(s.lastIndexOf(')')+2).split(' ');return f[0]==='Z'?'':f[19]||'';}catch(e){return '';}}
function current(){try{return JSON.parse(fs.readFileSync(record,'utf8'));}catch(e){if(e.code==='ENOENT')return null;throw e;}}
function alive(r){return !!r&&r.boot===boot&&typeof r.start==='string'&&r.start!==''&&identity(r.pid)===r.start;}
function delay(ms){return new Promise(function(r){setTimeout(r,ms);});}
function addHook(){var d=fs.lstatSync(path.dirname(hook));if(!d.isDirectory()||d.uid!==0||(d.mode&18))throw new Error('Missing or unsafe Homebrew startup directory.');try{if(fs.readlinkSync(hook)!==path.join(dir,'manager-boot.sh'))throw new Error('Foreign launcher manager startup hook.');}catch(e){if(e.code!=='ENOENT')throw e;fs.symlinkSync(path.join(dir,'manager-boot.sh'),hook);}}
async function start(){if(alive(current())&&fs.existsSync(ready))return;if(alive(current()))throw new Error('Existing manager is not ready.');remove(record);remove(ready);addHook();var log=fs.openSync(path.join(dir,'manager.log'),'w',384);try{var p=cp.spawn(process.execPath,[__filename,'run'],{detached:true,stdio:['ignore',log,log]});p.unref();p.on('error',function(){});}finally{fs.closeSync(log);}for(var i=0;i<40;i++){if(alive(current())&&fs.existsSync(ready))return;await delay(250);}throw new Error('Launcher manager did not start.');}
async function stop(uninstall){var r=current();if(alive(r)){process.kill(r.pid,'SIGTERM');for(var i=0;i<80&&alive(r);i++)await delay(250);if(alive(r))throw new Error('Launcher manager is busy; wait for its current operation.');}remove(record);remove(ready);if(uninstall){try{if(fs.readlinkSync(hook)!==path.join(dir,'manager-boot.sh'))throw new Error('Foreign manager hook.');remove(hook);}catch(e){if(e.code!=='ENOENT')throw e;}}}
async function daemon(){
    fs.writeFileSync(record,JSON.stringify({pid:process.pid,start:identity(process.pid),boot:boot}),{flag:'wx',mode:384});fs.writeFileSync(ready,'ready',{mode:384});
    var syncError='', started=Date.now(), stopping=false, restartAfter=false, last='', message='', busy=false, attempted='', requestId='', published='', publishedAt=0, warned=false, lastReady=null, lastSync=0;
    try{var previous=JSON.parse(fs.readFileSync(resultFile,'utf8'));if(previous&&previous.time>=Date.now()-300000&&typeof previous.id==='string'&&typeof previous.message==='string'){last=requestId=previous.id;message=previous.message;}}catch(e){};process.on('SIGTERM',function(){stopping=true;});process.on('SIGINT',function(){stopping=true;});
    function publish(){try{var v=installed(), st=getState(), data={protocol:1,installed:v,enabled:enabled(),ready:serviceReady(),liveEnabled:preference(),liveConfigured:configured(),official:!!(st&&st.version===v&&st.official),busy:busy,id:requestId,message:message||syncError}, serialized=JSON.stringify(data), now=Date.now();if(serialized===published&&now-publishedAt<8000)return;data.updated=Math.floor(now/1000);privateConfig(function(d,owner){atomic(path.join(d,'launcher-manager-status.json'),JSON.stringify(data),384,owner);published=serialized;publishedAt=now;});}catch(e){if(!warned){console.error('Launcher manager status unavailable.');warned=true;}}}
    async function perform(action,v){
        if(action==='live-enable'||action==='live-disable'){
            await changeLiveReplacement(action==='live-enable');
            return;
        }
        if(action==='disable'){if(enabled()||fs.existsSync(path.join(dir,'service.json')))await service('disable');await syncMode(false);return;}
        if(action==='enable'&&v&&installed()===v){await service('enable');await syncMode(serviceReady());return;}
        return installRelease(v,action!=='update'||enabled());
    }
    try{while(!stopping){try{
        var v=nativeVersion(), old=getState(), r=readRequest(), action='';
        if(r&&r.id!==last){last=r.id;requestId=r.id;action=r.action;}
        else if(old&&enabled()&&autoUpdate(v,old,true,nativeOfficial(v),attempted)){attempted=v;requestId='';action='update';}
        if(action){busy=true;message='Working on launcher '+action+'…';publish();var pulse=setInterval(publish,3000);try{restartAfter=!!(await perform(action,v));message='Launcher '+action+' complete.';}catch(e){message=String(e.message||'Launcher operation failed.').slice(0,240);console.error(message);}finally{clearInterval(pulse);busy=false;atomic(resultFile,JSON.stringify({time:Date.now(),id:requestId,message:message}),384);if(restartAfter)stopping=true;}}
        // Do not reclaim Home if Glasshouse disarmed the existing service.
        // Leave boot startup a short grace period for the separate Home hook.
        var routeReady=serviceReady();if(old||getState()){
            var desired=[routeReady,preference(),configured()].join(':');
            if(desired!==lastReady&&(!enabled()||routeReady||Date.now()-started>45000)&&Date.now()-lastSync>5000){
                // A failed EIM request must not suppress the Settings heartbeat
                // or hide the controls needed to recover from it.
                lastSync=Date.now();publish();var syncPulse=setInterval(publish,3000);
                try{await syncMode(routeReady);lastReady=desired;syncError='';}
                catch(e){var reason='Live TV input synchronization failed. '+String(e.message||'').slice(0,160);if(reason!==syncError)console.error(reason);syncError=reason;}
                finally{clearInterval(syncPulse);}
            }
        }
        publish();
    }catch(e){if(!warned){console.error('Launcher manager could not inspect local state.');warned=true;}}if(!stopping)await delay(2000);}}finally{remove(ready);remove(record);if(restartAfter){var next=cp.spawn(process.execPath,[__filename,'start'],{detached:true,stdio:'ignore'});next.on('error',function(){});next.unref();}}
}
async function main(){rootDir();var action=process.argv[2];preference();if(action==='start'||action==='boot')await start();else if(action==='stop'||action==='remove')await stop(action==='remove');else if(action==='run')await daemon();else if(action==='sync-mode')await syncMode(serviceReady());else if(action==='live-disable-local'){
    await stop(false);try{
        if(privateConfig(function(d){return fs.existsSync(path.join(d,'launcher-manager-request.json'));}))throw new Error('A launcher request is pending. Wait for completion, then retry.');
        await changeLiveReplacement(false);
    }finally{await start();}
    console.log('Live TV replacement disabled; Webzy Bar unchanged.');
}else if(action==='status'){console.log(JSON.stringify({managerRunning:alive(current()),installed:installed(),enabled:enabled(),ready:serviceReady(),liveEnabled:preference(),liveConfigured:configured()},null,2));}else if(action==='record-local'){var v=process.argv[3];if(!validVersion(v)||installed()!==v)throw new Error('Local launcher version mismatch.');setState(v,false);}else throw new Error('Unknown manager action.');}
module.exports={manifest:manifest,decodeHelper:decodeHelper,installerEvent:installerEvent,compare:compare,autoUpdate:autoUpdate,changeLiveReplacement:changeLiveReplacement};
if(require.main===module)main().catch(function(e){console.error(e.message);process.exitCode=1;});
