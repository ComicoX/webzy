/* SPDX-License-Identifier: GPL-3.0-or-later */
'use strict';
// Only the explicitly enabled, root-private launcher helper is managed here.
var fs=require('fs'),path=require('path'),cp=require('child_process');
var bootId=fs.readFileSync('/proc/sys/kernel/random/boot_id','utf8').trim();
var dir=__dirname, record=path.join(dir,'service.json'), ready=path.join(dir,'service-ready'), enabled=path.join(dir,'service-enabled');
var hook='/var/lib/webosbrew/init.d/95-webzy-launcher', target=path.join(dir,'boot.sh');
function identity(pid){
    if(!Number.isInteger(pid)||pid<=1)return '';
    try{var s=fs.readFileSync('/proc/'+pid+'/stat','utf8'), fields=s.slice(s.lastIndexOf(')')+2).split(' ');if(fields[0]==='Z')return '';return fields[19]||'';}catch(e){return '';}
}
function read(){try{var r=JSON.parse(fs.readFileSync(record,'utf8'));if(!r||!Number.isInteger(r.pid)||r.pid<=1||typeof r.start!=='string'||!/^\d+$/.test(r.start)||typeof r.boot!=='string')throw new Error('Invalid launcher service record.');return r;}catch(e){if(e.code==='ENOENT')return null;throw e;}}
function alive(r){return !!r&&r.boot===bootId&&identity(r.pid)===r.start;}
function remove(file){try{fs.unlinkSync(file);}catch(e){if(e.code!=='ENOENT')throw e;}}
function isEnabled(){return fs.existsSync(enabled);}
function claim(){
    if(!isEnabled())throw new Error('Persistent launcher is disabled.');
    var r={pid:process.pid,start:identity(process.pid),boot:bootId};
    if(!r.start)throw new Error('Cannot identify launcher process.');
    fs.writeFileSync(record,JSON.stringify(r),{mode:384,flag:'wx'});
    remove(ready);
    return {ready:function(){fs.writeFileSync(ready,String(r.pid),{mode:384});},release:function(){var current=read();if(current&&current.pid===r.pid&&current.start===r.start&&current.boot===r.boot){remove(ready);remove(record);}}};
}
function isReady(r){try{return alive(r)&&fs.readFileSync(ready,'utf8')===String(r.pid);}catch(e){return false;}}
function delay(ms){return new Promise(function(resolve){setTimeout(resolve,ms);});}
function checkHook(){try{if(fs.readlinkSync(hook)!==target)throw new Error('Foreign startup hook; refusing to overwrite.');return true;}catch(e){if(e.code==='ENOENT')return false;throw e;}}
function addHook(){var d=fs.lstatSync(path.dirname(hook));if(!d.isDirectory()||d.uid!==0||(d.mode&18))throw new Error('Unsafe or missing Homebrew startup directory.');if(!checkHook())fs.symlinkSync(target,hook);}
function removeHook(){if(checkHook())remove(hook);}
function recover(){var r=read();if(alive(r))return false;if(r){require('./home').route().restore();remove(ready);remove(record);}return true;}
async function start(){
    if(!isEnabled())throw new Error('Persistent launcher is disabled.');
    if(!fs.existsSync('/media/developer/apps/usr/palm/applications/dev.webzy.launcher/appinfo.json')){recover();throw new Error('Webzy Bar is not installed.');}
    if(!recover()){for(var k=0;k<100;k++){if(isReady(read()))return;if(!alive(read())||!isEnabled())break;await delay(250);}throw new Error('Existing launcher service did not become ready.');}
    if(fs.existsSync(path.join(dir,'home-backup.json')))throw new Error('Stop temporary Home session and restore its mapping first.');
    // Do not leak capabilities into logs; the server emits only fixed diagnostics.
    var log=fs.openSync(path.join(dir,'service.log'),'w',384), proc;
    try{proc=cp.spawn(process.execPath,[path.join(dir,'server.js'),'--persistent'],{detached:true,stdio:['ignore',log,log]});}finally{fs.closeSync(log);}
    var spawnError;proc.on('error',function(e){spawnError=e;});proc.unref();
    for(var i=0;i<100;i++){if(spawnError)throw spawnError;if(isReady(read()))return;if(proc.exitCode!==null||proc.signalCode!==null)break;if(!isEnabled())break;await delay(250);}
    var r=read();if(alive(r)&&r.pid===proc.pid){process.kill(r.pid,'SIGTERM');for(var j=0;j<60&&alive(r);j++)await delay(250);}
    throw new Error('Launcher service did not become ready; inspect launcher-service-status.');
}
async function stop(){
    // Disable boot/start before signalling. Do not kill unrelated or reused PIDs.
    remove(enabled);removeHook();var r=read();
    if(alive(r)){process.kill(r.pid,'SIGTERM');for(var i=0;i<80&&alive(r);i++)await delay(250);if(alive(r))throw new Error('Launcher service did not stop; retry disable.');}
    recover();
    console.log('Persistent launcher disabled; previous Home mapping restored (if owned).');
}
async function main(){
    var action=process.argv[2];
    if(action==='enable'){
        if(!isEnabled()&&fs.existsSync(path.join(dir,'home-backup.json'))&&!read())throw new Error('Restore the temporary Home test first.');
        addHook();fs.writeFileSync(enabled,'',{mode:384});
        try{await start();console.log('Persistent Webzy Bar ready. Press Home; SSH can now disconnect.');}catch(e){await stop();throw e;}
    }else if(action==='disable')await stop();
    else if(action==='boot'){
        // Bounded startup retry only; never wrestle with user mapping changes later.
        for(var i=0;i<3&&isEnabled();i++){try{await start();return;}catch(e){if(i===2)throw e;await delay(10000);}}
    }else if(action==='status'){
        var r=read();console.log('Persistent launcher: '+(isEnabled()?'enabled':'disabled')+'; '+(isReady(r)?'ready':alive(r)?'starting':'not running'));
        try{console.log(fs.readFileSync(path.join(dir,'service.log'),'utf8').slice(-4000));}catch(e){if(e.code!=='ENOENT')throw e;}
    }else throw new Error('Expected enable, disable, boot or status.');
}
module.exports={claim:claim,isEnabled:isEnabled,identity:identity,alive:alive,disarm:function(){remove(enabled);}};
if(require.main===module)main().catch(function(e){console.error(e.message);process.exitCode=1;});
