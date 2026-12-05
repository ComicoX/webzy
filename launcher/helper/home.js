/* SPDX-License-Identifier: GPL-3.0-or-later */
'use strict';
// Opt-in temporary Home route through the already installed Glasshouse Qt filter.
// Never edit its files, change the filter chain or install a firmware patch.
var fs=require('fs'), path=require('path'), child=require('child_process'), crypto=require('crypto');
var APP='dev.webzy.launcher', OLD='com.tvweb.homebar', MAP='glasshouse.remoteKeys';
var CHAIN='com.webos.surfacemanager.keyFilters', FILTER='/var/lib/tvweb/remotekeys-filter.js';
var SERVICE='luna://com.webos.service.config/';
function luna(uri,p){
    var r=JSON.parse(child.execFileSync('/usr/bin/luna-send',['-n','1','-w','3000',uri,JSON.stringify(p)],{timeout:5000,killSignal:'SIGKILL',maxBuffer:65536,encoding:'utf8',stdio:['inherit','pipe','pipe']}));
    if(!r||r.returnValue!==true)throw new Error('TV rejected '+uri);
    return r;
}
function readMap(call){
    var r=call(SERVICE+'getConfigs',{configNames:[MAP,CHAIN]});
    var map=r.configs&&r.configs[MAP], chain=r.configs&&r.configs[CHAIN];
    if(!map||typeof map!=='object'||Array.isArray(map)||!map.keys||typeof map.keys!=='object'||Array.isArray(map.keys))throw new Error('No compatible Glasshouse key configuration.');
    return {map:map,chain:chain};
}
function writeMap(call,map){var configs={};configs[MAP]=map;call(SERVICE+'setConfigs',{configs:configs});}
function makeRoute(file,call,verifyFilter){
    var owner=null;
    function backup(){
        var st=fs.lstatSync(file);
        if(!st.isFile()||st.uid!==process.getuid()||(st.mode&511)!==384||st.size>1024)throw new Error('Invalid Home recovery file.');
        var r=JSON.parse(fs.readFileSync(file,'utf8'));
        if(r.version!==1||r.previous!==OLD||typeof r.owner!=='string'||!/^[0-9a-f]{32}$/.test(r.owner))throw new Error('Invalid Home recovery target.');
        return r;
    }
    function restore(){
        var record;try{record=backup();}catch(e){if(e.code==='ENOENT')return false;throw e;}
        if(owner&&record.owner!==owner)return false;
        var map=readMap(call).map;
        // If Glasshouse or the user already changed Home, do not overwrite it.
        if(map.home===APP){map.home=OLD;writeMap(call,map);if(readMap(call).map.home===APP)throw new Error('Home restoration not confirmed.');}
        fs.unlinkSync(file);return true;
    }
    function enable(){
        var state=readMap(call), map=state.map;
        if(!Array.isArray(state.chain)||!state.chain[0]||state.chain[0].file!==FILTER||state.chain[0].handler!=='handleGlasshouseKeys'||!verifyFilter())throw new Error('Compatible Glasshouse JavaScript key filter is not active.');
        if(map.home!==OLD||map.starting)throw new Error('Select Glasshouse Bar as the launcher in its dashboard first (not Glasshouse Home).');
        // Exclusive, root-private recovery record must exist before modifying configd.
        var nextOwner=crypto.randomBytes(16).toString('hex');
        fs.writeFileSync(file,JSON.stringify({version:1,previous:OLD,owner:nextOwner}),{flag:'wx',mode:384});owner=nextOwner;
        try{map.home=APP;writeMap(call,map);if(readMap(call).map.home!==APP)throw new Error('Home mapping was not confirmed.');}
        catch(e){try{restore();}catch(ignored){}throw e;}
    }
    return {enable:enable,restore:restore,ownsBackup:function(){try{return !!owner&&backup().owner===owner;}catch(e){if(e.code==='ENOENT')return false;throw e;}},stillEnabled:function(){try{return !!owner&&backup().owner===owner&&readMap(call).map.home===APP;}catch(e){if(e.code==='ENOENT')return false;throw e;}}};
}
function realRoute(){return makeRoute(path.join(__dirname,'home-backup.json'),luna,function(){
    var st=fs.statSync(FILTER);if(!st.isFile()||st.size>1024*1024)return false;
    var src=fs.readFileSync(FILTER,'utf8');return src.indexOf('glasshouse.remoteKeys')>=0&&src.indexOf('Qt.Key_Super_L')>=0&&src.indexOf('value.home')>=0&&src.indexOf('applicationManager.launch(id')>=0;
});}
// Launch/relaunch event opens one bridge handoff. Our own SAM relaunch is ignored.
// Close/stop (or an authenticated close request) rearms for the next physical Home.
function session(launch){
    var active=false;
    return {
        event:function(r){if(!r||r.appId!==APP)return;
            if(r.event==='close'||r.event==='stop'){active=false;return;}
            if((r.event==='launch'||r.event==='relaunch')&&!active){active=true;launch();}
        },
        closing:function(){active=false;},
        isActive:function(){return active;}
    };
}
// Keep stdin open: luna-send can exit silently on EOF. A PTY also avoids
// buffered subscription replies; use the same fixed script wrapper as install.
function subscribe(onMessage,onFailure,spawn,kind){
    var uri=kind==='power'?'luna://com.webos.service.tvpower/power/getPowerState':'luna://com.webos.applicationManager/getAppLifeEvents';
    var sub=(spawn||child.spawn)('script',['-qc',"exec /usr/bin/luna-send -i "+uri+" '{\"subscribe\":true}'",'/dev/null'],{stdio:['pipe','pipe','pipe']});
    var ending=false,pending='';
    function close(){
        if(ending)return;ending=true;
        sub.stdin.destroy();sub.stdout.destroy();sub.stderr.destroy();
        sub.kill('SIGTERM');
        var kill=setTimeout(function(){if(sub.exitCode===null&&sub.signalCode===null)sub.kill('SIGKILL');},1000);
        kill.unref();
    }
    function fail(message){if(!ending){close();onFailure(message);}}
    sub.stdin.on('error',function(){});sub.stderr.on('data',function(){});
    sub.on('error',function(){fail('Could not start TV lifecycle subscription (script/luna-send).');});
    sub.on('exit',function(){fail('TV lifecycle subscription ended.');});
    sub.stdout.setEncoding('utf8');
    sub.stdout.on('data',function(chunk){
        if(ending)return;pending+=chunk;
        if(pending.length>131072){fail('TV lifecycle reply exceeded the limit.');return;}
        var lines=pending.split('\n');pending=lines.pop();
        lines.forEach(function(line){
            if(ending||!line.trim())return;
            var r;try{r=JSON.parse(line);}catch(e){fail('Invalid TV lifecycle response.');return;}
            if(!r||typeof r!=='object'||Array.isArray(r)){fail('Invalid TV lifecycle response.');return;}
            if(r.returnValue===false){fail('TV rejected lifecycle subscription.');return;}
            onMessage(r);
        });
    });
    return {close:close};
}
module.exports={route:realRoute,makeRoute:makeRoute,session:session,subscribe:subscribe,luna:luna};
if(require.main===module){try{if(process.argv[2]!=='restore')throw new Error('Expected restore');realRoute().restore();console.log('Previous Home mapping restored (or no Webzy override).');}catch(e){console.error(e.message);process.exitCode=1;}}
