/* SPDX-License-Identifier: GPL-3.0-or-later */
'use strict';
// Authenticated loopback helper. No LAN listener.
var http = require('http'), crypto = require('crypto'), child = require('child_process'), fs = require('fs');
var createBridge = require('./bridge');
var APP = 'dev.webzy.launcher', CONFIG = '/media/developer/temp/io.github.comicox.webzy-config';
var MAX_BODY = 4096;
function makeServer(dispatch, capability, onClose, onQueue, onDeparture) {
    var token = Buffer.from('Bearer ' + capability);
    var sockets = [], server, artInFlight=0, tickets=Object.create(null);
    function pruneTickets(){var now=Date.now();Object.keys(tickets).forEach(function(k){if(tickets[k].until<now)delete tickets[k];});}
    function sendImage(res,result){
        artInFlight++;var released=false;function release(){if(!released){released=true;artInFlight--;}}res.on('finish',release);res.on('close',release);
        res.writeHead(200,{'Content-Type':result.mime,'Content-Length':result.image.length,'Cache-Control':'no-store','X-Content-Type-Options':'nosniff','Referrer-Policy':'no-referrer','Access-Control-Allow-Origin':'null','Vary':'Origin','Connection':'close'});res.end(result.image);
    }
    function equal(value) {
        if (typeof value !== 'string') return false;
        var b = Buffer.from(value);
        return b.length === token.length && crypto.timingSafeEqual(b, token);
    }
    function respond(res, status, value) {
        res.writeHead(status, {'Content-Type':'application/json; charset=utf-8','Cache-Control':'no-store','X-Content-Type-Options':'nosniff','Access-Control-Allow-Origin':'null','Vary':'Origin','Connection':'close'});
        res.end(JSON.stringify(value));
    }
    function deny(res) { respond(res,403,{returnValue:false,errorText:'Unauthorized local launcher request.'}); }
    server = http.createServer(function(req,res){
        var origin = req.headers.origin, address = server.address();
        if (!address || req.headers.host !== '127.0.0.1:'+address.port || (origin !== undefined && origin !== 'null')) {deny(res);return;}
        // Single-image, short-lived capability. Never put the session bearer in a URL.
        if(req.method==='GET'&&/^\/image\/[0-9a-f]{32}$/.test(req.url)){
            pruneTickets();var key=req.url.slice(7), ticket=tickets[key];
            if(!ticket){deny(res);return;}
            if(artInFlight>=3){respond(res,429,{returnValue:false});return;}
            delete tickets[key];
            var image=dispatch(APP,'artwork',ticket.payload);
            if(!image.returnValue||!Buffer.isBuffer(image.image)){respond(res,404,{returnValue:false});return;}
            sendImage(res,image);return;
        }
        var method = req.url.slice(1);
        if (['snapshot','artwork','queue','close','depart'].indexOf(method) < 0) {respond(res,404,{returnValue:false,errorText:'Unknown launcher operation.'});return;}
        if (req.method === 'OPTIONS' && origin === 'null' && req.headers['access-control-request-method'] === 'POST') {
            res.writeHead(204,{'Access-Control-Allow-Origin':'null','Access-Control-Allow-Methods':'POST','Access-Control-Allow-Headers':'authorization,content-type','Access-Control-Allow-Private-Network':'true','Access-Control-Max-Age':'0','Cache-Control':'no-store','Vary':'Origin','Connection':'close'});res.end();return;
        }
        if (req.method !== 'POST' || !equal(req.headers.authorization) || req.headers['content-type'] !== 'application/json') {deny(res);return;}
        if (Number(req.headers['content-length'] || 0) > MAX_BODY) {respond(res,413,{returnValue:false,errorText:'Request too large.'});return;}
        var chunks=[], length=0;
        req.on('data',function(b){length+=b.length;if(length>MAX_BODY){req.destroy();return;}chunks.push(b);});
        req.on('end',function(){
            if(length>MAX_BODY)return;
            var p;try{p=JSON.parse(Buffer.concat(chunks).toString('utf8'));}catch(e){respond(res,400,{returnValue:false,errorText:'Invalid request.'});return;}
            if(!p||typeof p!=='object'||Array.isArray(p)){respond(res,400,{returnValue:false,errorText:'Invalid request.'});return;}
            if(method==='depart'){
                if(typeof p.id!=='string'||! /^[a-zA-Z0-9._-]{1,128}$/.test(p.id)){respond(res,400,{returnValue:false,errorText:'Invalid application ID.'});return;}
                if(onDeparture)onDeparture(p.id);respond(res,200,{returnValue:true});return;
            }
            if(method==='close'){respond(res,200,{returnValue:true});if(onClose)onClose();return;}
            var result=dispatch(APP,method,p);
            if(method==='queue'&&result.returnValue===true&&onQueue)onQueue(p.action);
            if(method==='artwork'&&result.returnValue===true&&Buffer.isBuffer(result.image)){
                pruneTickets();if(Object.keys(tickets).length>=24){respond(res,429,{returnValue:false,errorText:'Artwork bridge busy; retry.'});return;}
                var id=crypto.randomBytes(16).toString('hex');
                tickets[id]={until:Date.now()+30000,payload:{scope:p.scope,key:p.key}};
                respond(res,200,{returnValue:true,ticket:id});return;
            }
            respond(res,200,result);
        });
        req.on('error',function(){});
    });
    server.maxConnections=12;server.maxHeadersCount=24;server.setTimeout(8000,function(socket){socket.destroy();});
    server.on('connection',function(socket){sockets.push(socket);socket.on('close',function(){var i=sockets.indexOf(socket);if(i>=0)sockets.splice(i,1);});});
    server.stop=function(){tickets=Object.create(null);server.close();sockets.slice().forEach(function(s){s.destroy();});};
    return server;
}
function run(){
    var persistent=process.argv[2]==='--persistent', homeMode=persistent||process.argv[2]==='--home', home=homeMode?require('./home'):null;
    var service=persistent?require('./service'):null, lease=persistent?service.claim():null;
    console.log('Webzy Bar helper starting ('+(homeMode?'Home routing':'manual overlay')+').');
    var dispatch=createBridge(CONFIG), lifecycle=null;
    var cap=crypto.randomBytes(32).toString('hex'), server, limit, check, sub, powerSub, launchChild, ackTimer, route, state, ownsRoute=false, ending=false;
    function stop(code){
        if(ending)return;ending=true;clearTimeout(limit);clearTimeout(ackTimer);clearInterval(check);
        if(sub)sub.close();
        if(powerSub)powerSub.close();
        if(lifecycle)lifecycle.stop();
        if(launchChild)launchChild.kill('SIGKILL');
        if(server)server.stop();
        var restored=true;
        if(ownsRoute){
            try{if(route.restore()){console.log('Previous Home mapping restored.');try{home.luna('luna://com.webos.applicationManager/closeByAppId',{id:APP});}catch(e){}}}catch(e){console.error('Home restore failed: run launcher-home-restore.');restored=false;code=1;}
        }
        if(lease&&restored){try{if(!route||!route.ownsBackup())lease.release();}catch(e){console.error('Could not verify recovery record; run launcher-home-restore.');code=1;}}
        process.exitCode=code||0;
        // Bound shutdown even if a platform child fails to close its pipes.
        setTimeout(function(){process.exit(process.exitCode);},2000).unref();
    }
    function launch(){
        if(ending||launchChild)return;
        var args=['-n','1','-w','5000','luna://com.webos.applicationManager/launch',JSON.stringify({id:APP,params:{webzyBridgePort:server.address().port,webzyBridgeToken:cap}})];
        // Do not log launch parameters (the ephemeral capability is private).
        launchChild=child.execFile('/usr/bin/luna-send',args,{timeout:10000,killSignal:'SIGKILL',maxBuffer:16384},function(err,stdout){
            launchChild=null;if(ending)return;
            var reply;try{reply=JSON.parse(stdout);}catch(e){}
            if(err||!reply||reply.returnValue!==true){console.error('TV did not acknowledge Webzy Bar launch.');stop(1);return;}
            if(!persistent)console.log('Webzy Bar launch acknowledged. Use Back to close the overlay.');
        });
    }
    function watchHome(){
        route=home.route();state=home.session(launch);
        if(persistent){
            var sam='luna://com.webos.applicationManager/', lastForeground='', returnRequest='', returnDeadline=0;
            function readForeground(){
                // Prefer the actual card, not an overlay or notification.
                var r;try{r=home.luna(sam+'getForegroundAppInfo',{extraInfo:true});}catch(e){r=home.luna(sam+'getForegroundAppInfo',{});}
                if(Array.isArray(r.foregroundAppInfo)){
                    var cards=r.foregroundAppInfo.filter(function(a){return a&&a.windowType==='_WEBOS_WINDOW_TYPE_CARD'&&typeof a.appId==='string';});
                    if(cards.length===1)return cards[0].appId;
                    if(cards.length>1)return '';
                }
                return typeof r.appId==='string'?r.appId:'';
            }
            lifecycle=require('./lifecycle').controller({
                delay:setTimeout,cancel:clearTimeout,note:console.log,enabled:dispatch.liveEnabled,
                dedicated:function(){var r=dispatch.status();if(r.version!==1||!r.ready||r.liveService!==true||!Number.isInteger(r.pid)||r.pid<=1)return false;
                    try{var running=fs.statSync('/proc/'+r.pid+'/exe'), installed=fs.statSync('/media/developer/apps/usr/palm/applications/io.github.comicox.webzy/webzy');
                        return running.dev===installed.dev&&running.ino===installed.ino;}catch(e){return false;}
                },
                powerActive:function(){var r=home.luna('luna://com.webos.service.tvpower/power/getPowerState',{});return r.state==='Active'&&(!r.onOff||r.onOff==='on');},
                selected:function(){var r=home.luna('luna://com.webos.service.eim/getAllInputStatus',{});if(!Array.isArray(r.devices)||!r.devices.every(function(d){return d&&typeof d.chosen==='boolean';})||!r.devices.some(function(d){return d.id==='MVPD_IP-io.github.comicox.webzy'&&d.appId==='io.github.comicox.webzy';}))return false; if(r.devices.some(function(d){return d.appId!=='io.github.comicox.webzy'&&d.chosen===true;}))return false;return r.devices.some(function(d){return d.id==='MVPD_IP-io.github.comicox.webzy'&&d.chosen===true;})?true:'none';},
                foreground:function(){var fg=readForeground();if(fg!==lastForeground){lastForeground=fg;console.log('Foreground card: '+(/^[a-zA-Z0-9._-]{1,128}$/.test(fg)?fg:'unavailable'));}return fg;},
                overlayOpen:function(){return state.isActive();},
                suspend:function(){console.log(dispatch.suspend()?'Dedicated Live TV suspension requested.':'Dedicated Live TV suspension mailbox busy.');},
                restore:function(fg){var id=dispatch.restore();if(!id)return false;
                    try{if(fg!=='io.github.comicox.webzy')home.luna(sam+'launch',{id:'io.github.comicox.webzy'});}catch(e){dispatch.cancelRestore(id);throw e;}
                    returnRequest=id;returnDeadline=Date.now()+45000;console.log('Restoring dedicated Live TV after app exit or wake.');return true;}

            });
        }
        console.log('Subscribing to TV application lifecycle...');
        var ready=false;
        ackTimer=setTimeout(function(){console.error('No TV lifecycle subscription acknowledgement.');stop(1);},8000);
        sub=home.subscribe(function(r){
            if(ending)return;
            if(!ready){
                if(r.returnValue!==true||r.subscribed!==true)return;
                clearTimeout(ackTimer);
                console.log('Lifecycle subscription acknowledged; checking Glasshouse Home mapping...');
                try{if(persistent&&!service.isEnabled())throw new Error('Persistent launcher disabled.');route.enable();ownsRoute=true;ready=true;if(lease)lease.ready();}catch(e){console.error(e.message);stop(1);return;}
                if(persistent){
                    console.log('Home mapping confirmed. Persistent Webzy Bar ready; press Home.');
                    lifecycle.observe();
                    powerSub=home.subscribe(function(r){if(!ending)lifecycle.power(r);},function(){console.error('Power subscription unavailable; wake restoration disabled. App-close restoration still checks TV power.');},null,'power');
                }
                else{console.log('Home mapping confirmed. Opening Webzy Bar once; then use Home. Ctrl-C restores Glasshouse Bar (30-minute limit).');state.event({appId:APP,event:'launch'});}
                check=setInterval(function(){try{if((persistent&&!service.isEnabled())||!route.stillEnabled()){if(persistent)service.disarm();console.log('Home mapping changed outside Webzy. Ending session.');stop(0);}else if(lifecycle){lifecycle.observe();if(returnRequest){var st=dispatch.status();if(st.lastCommandId===returnRequest){console.log('Native Live TV return result: '+(['accepted','busy','notReady','disabled','unavailable','expired','scopeMismatch','notFound'].indexOf(st.lastCommandResult)>=0?st.lastCommandResult:'unknown'));returnRequest='';}else if(Date.now()>returnDeadline){console.log('Native Live TV return not acknowledged.');returnRequest='';}}}}catch(e){console.error('Could not verify Home mapping: '+e.message);stop(1);}},5000);
                return;
            }
            state.event(r);
            if(lifecycle)lifecycle.event(r);
        },function(message){console.error(message);stop(1);});
    }
    server=makeServer(dispatch,cap,function(){if(homeMode){if(state)state.closing();}else setTimeout(function(){stop(0);},100);},function(action){if(lifecycle)lifecycle.selection(action);},function(id){if(lifecycle)lifecycle.departure(id);});
    server.on('error',function(){console.error('Could not start local Webzy Bar helper.');stop(1);});
    server.listen(0,'127.0.0.1',function(){
        if(homeMode)watchHome();else launch();
        if(!persistent)limit=setTimeout(function(){console.log('Webzy Bar test session expired.');stop(0);},(homeMode?30:10)*60*1000);
    });
    process.on('SIGINT',function(){stop(0);});process.on('SIGTERM',function(){stop(0);});process.on('SIGHUP',function(){stop(0);});
}
module.exports=makeServer;
if(require.main===module)run();
