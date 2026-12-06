/* SPDX-License-Identifier: GPL-3.0-or-later */
(function(){
    'use strict';
    var model=window.WebzyBarModel, port=window.WEBZY_GLASSHOUSE_PORT, base='http://localhost:'+port;
    var sam='luna://com.webos.applicationManager/launch', bridgePort=0, bridgeToken='';
    function launchInfo(){try{return JSON.parse((window.PalmSystem&&window.PalmSystem.launchParams)||'{}')||{};}catch(e){return {};}}
    function useBridge(p){if(p&&typeof p.webzyBridgePort==='number'&&p.webzyBridgePort>=1024&&p.webzyBridgePort<=65535&&Math.floor(p.webzyBridgePort)===p.webzyBridgePort&&typeof p.webzyBridgeToken==='string'&&/^[0-9a-f]{64}$/.test(p.webzyBridgeToken)){bridgePort=p.webzyBridgePort;bridgeToken=p.webzyBridgeToken;return true;}return false;}
    useBridge(launchInfo());
    var names=['Apps','Continue watching','Recently added'], rows=[model.catalogue(null,base),[],[]];
    var row=0, focus=0, start=0, generation=0, sessionGeneration=0, busy=!bridgeToken, closed=false, snap=null, catalogue=null;
    var notices=[bridgeToken?'Loading app catalogue…':'Waiting for Webzy launcher helper…','Loading Webzy Home…','Loading Webzy Home…'];
    var tiles=document.getElementById('tiles'), viewport=document.getElementById('viewport'), heading=document.getElementById('heading'), notice=document.getElementById('notice');
    var nav=document.querySelectorAll('#pages button');
    var visibleCount=8, lastRelaunch=0, artworkRequests=[], artworkTimers=[], artworkQueue=[], artworkActive=0;
    function elem(tag,cls,value){var e=document.createElement(tag);if(cls)e.className=cls;if(value!==undefined)e.textContent=value;return e;}
    function call(uri,p,cb){
        var done=false, bridge, timer;
        function finish(result){if(done)return;done=true;clearTimeout(timer);if(bridge&&typeof bridge.cancel==='function'){try{bridge.cancel();}catch(e){}}cb(result);}
        timer=setTimeout(function(){finish(null);},5500);
        try{bridge=new window.PalmServiceBridge();bridge.onservicecallback=function(raw){var result=null;try{result=JSON.parse(raw);}catch(e){}finish(result);};bridge.call(uri,JSON.stringify(p));}catch(e){finish(null);}
    }
    function bridge(method,p,cb){
        if(!bridgePort||!bridgeToken){cb({returnValue:false,errorText:'Waiting for Webzy launcher helper. Use launcher-run or launcher-home.'});return;}
        var req=new XMLHttpRequest(),done=false;
        function finish(r){if(done)return;done=true;cb(r);}
        try{req.open('POST','http://127.0.0.1:'+bridgePort+'/'+method,true);req.timeout=5000;req.setRequestHeader('Content-Type','application/json');req.setRequestHeader('Authorization','Bearer '+bridgeToken);req.onload=function(){var r=null;try{if(req.responseText.length<1200000)r=JSON.parse(req.responseText);}catch(e){}finish(r);};req.onerror=req.ontimeout=function(){finish(null);};req.send(JSON.stringify(p));}catch(e){finish(null);}
        return req;
    }
    function getCatalogue(cb){
        var req=new XMLHttpRequest();var done=false;
        function finish(r){if(done)return;done=true;cb(r);}
        try{req.open('GET',base+'/api/home/catalogue',true);req.timeout=4000;req.onload=function(){var r=null;try{if(req.status===200&&req.responseText.length<1048576)r=JSON.parse(req.responseText);}catch(e){}finish(r);};req.onerror=req.ontimeout=function(){finish(null);};req.send();}catch(e){finish(null);}
    }
    function clearArtwork(){artworkRequests.forEach(function(r){if(r)r.abort();});artworkRequests=[];artworkTimers.forEach(clearTimeout);artworkTimers=[];artworkQueue=[];artworkActive=0;}
    function close(){if(closed)return;closed=true;sessionGeneration++;generation++;clearArtwork();document.getElementById('bar').style.display='none';document.getElementById('shade').style.display='none';bridge('close',{},function(){window.close();});bridgeToken='';bridgePort=0;setTimeout(function(){window.close();},250);}
    function activate(i){
        if(busy||closed||!rows[row][i])return;
        var tile=rows[row][i];busy=true;notice.textContent='Opening '+tile.name+'…';
        function failed(r){busy=false;notice.textContent=r&&r.errorText?r.errorText:'Could not open. Check the launcher service / TV permissions.';}
        function launch(id){call(sam,{id:id},function(r){if(r&&r.returnValue===true)close();else failed(r);});}
        if(tile.action){var p={action:tile.action};if(tile.action==='open'){p.scope=tile.scope;p.id=tile.id;}
            bridge('queue',p,function(r){if(r&&r.returnValue===true)launch('io.github.comicox.webzy');else failed(r);});
        }else bridge('depart',{id:tile.id},function(r){if(r&&r.returnValue===true)launch(tile.id);else failed(r);});
    }
    function addImage(visual,src){var image=elem('img');image.alt='';image.onerror=function(){if(image.parentNode)image.parentNode.removeChild(image);};image.src=src;visual.appendChild(image);}
    function pumpArtwork(){while(artworkActive<2&&artworkQueue.length){var job=artworkQueue.shift();if(job.gen===generation&&!closed){artworkActive++;loadArtwork(job,0);}}}
    function loadArtwork(job,attempt){
        var visual=job.visual,t=job.tile,gen=job.gen;
        if(closed||gen!==generation||!bridgeToken)return;
        var done=false;
        function finish(){if(done)return;done=true;if(gen===generation&&!closed){artworkActive--;pumpArtwork();}}
        function retry(reason){if(done||closed||gen!==generation)return;
            if(attempt<2){done=true;artworkTimers.push(setTimeout(function(){loadArtwork(job,attempt+1);},1200*(attempt+1)));}
            else{visual.title=reason;notice.textContent=reason;finish();}
        }
        artworkRequests.push(bridge('artwork',{scope:t.scope,key:t.artwork},function(r){
            if(closed||gen!==generation||done)return;
            if(!r||!r.returnValue||typeof r.ticket!=='string'||!/^[0-9a-f]{32}$/.test(r.ticket)){retry(r&&r.errorText?r.errorText:'Artwork request did not answer');return;}
            var image=elem('img'),timer;image.alt='';image.referrerPolicy='no-referrer';
            function failed(){clearTimeout(timer);image.onload=image.onerror=null;if(image.parentNode)image.parentNode.removeChild(image);retry('TV could not display cached artwork');}
            image.onload=function(){clearTimeout(timer);finish();};image.onerror=failed;
            timer=setTimeout(failed,8000);artworkTimers.push(timer);
            visual.appendChild(image);image.src='http://127.0.0.1:'+bridgePort+'/image/'+r.ticket;
        }));
    }
    function render(){
        var renderGeneration=++generation;clearArtwork();
        var current=rows[row];focus=Math.max(0,Math.min(focus,Math.max(0,current.length-1)));
        visibleCount=row===0?8:5;
        start=Math.max(0,Math.min(start,Math.max(0,current.length-visibleCount)));
        if(focus<start)start=focus;if(focus>=start+visibleCount)start=focus-visibleCount+1;
        heading.textContent=names[row];notice.textContent=notices[row];
        for(var n=0;n<nav.length;n++)nav[n].className=n===row?'current':'';
        tiles.textContent='';tiles.style.transform='';
        if(!current.length){tiles.appendChild(elem('div','empty',notices[row]||'Nothing here yet. Open Webzy to refresh.'));return;}
        current.slice(start,start+visibleCount).forEach(function(t,relative){
            var index=start+relative, button=elem('button','tile '+t.kind+(focus===index?' selected':''));button.type='button';button.setAttribute('data-index',String(index));
            var visual=elem('div','visual',t.kind==='app'?(t.action==='liveService'?'TV':t.name.slice(0,1).toUpperCase()):'');
            if(t.icon)addImage(visual,t.icon);
            if(t.artwork&&t.scope)artworkQueue.push({visual:visual,tile:t,gen:renderGeneration});
            else if(t.kind==='media')visual.title='No artwork key in Webzy snapshot';
            if(t.progress>0){var progress=elem('div','progress'),fill=elem('i');fill.style.width=(100*t.progress)+'%';progress.appendChild(fill);visual.appendChild(progress);}
            button.appendChild(visual);button.appendChild(elem('span','name',t.name));if(t.sub)button.appendChild(elem('span','sub',t.sub));
            button.addEventListener('mouseenter',function(){if(!busy)setFocus(index);});button.addEventListener('click',function(){if(!busy){setFocus(index);activate(index);}});tiles.appendChild(button);
        });
        if(row!==0&&current.slice(start,start+visibleCount).every(function(t){return !t.artwork;}))notice.textContent='No artwork keys in Webzy snapshot; refresh full Webzy.';
        pumpArtwork();
    }
    function setFocus(next){
        if(!rows[row].length)return;
        focus=Math.max(0,Math.min(rows[row].length-1,next));
        if(focus<start||focus>=start+visibleCount){render();return;}
        var items=tiles.querySelectorAll('.tile');for(var i=0;i<items.length;i++)items[i].className='tile '+rows[row][start+i].kind+(start+i===focus?' selected':'');
    }
    function setRow(next){if(next===row)return;row=next;focus=start=0;render();}
    for(var i=0;i<nav.length;i++)nav[i].addEventListener('click',function(){if(!busy)setRow(+this.getAttribute('data-row'));});
    document.addEventListener('keydown',function(ev){
        var k=ev.keyCode;if([37,38,39,40,13,461,8,27].indexOf(k)<0)return;
        ev.preventDefault();ev.stopPropagation();if(closed)return;
        if(k===461||k===8||k===27){close();return;}
        if(busy)return;
        if(k===13){if(!ev.repeat)activate(focus);return;}
        var moved=model.move(row,focus,k===38?-1:k===40?1:0,k===37?-1:k===39?1:0,rows);
        if(moved.row!==row)setRow(moved.row);else setFocus(moved.focus);
    },true);
    viewport.addEventListener('wheel',function(ev){if(!busy){ev.preventDefault();setFocus(focus+(ev.deltaY>0||ev.deltaX>0?1:-1));}});
    // Opening the overlay reads snapshots only: no tune, launch or other mutation.
    function refresh(){
        var session=sessionGeneration;
        getCatalogue(function(cat){if(closed||session!==sessionGeneration)return;catalogue=cat;rows[0]=model.catalogue(cat,base,!!(snap&&snap.liveReplacement));notices[0]=cat?'':'Glasshouse catalogue unavailable; check the dashboard port.';if(row===0)render();});
        bridge('snapshot',{},function(r){if(closed||session!==sessionGeneration)return;snap=r&&r.returnValue===true?r:null;rows[0]=model.catalogue(catalogue,base,!!(snap&&snap.liveReplacement));rows[1]=model.media(snap,'continueWatching');rows[2]=model.media(snap,'recentlyAdded');notices[1]=notices[2]=snap?'':'Webzy Home unavailable: '+(r&&r.errorText?r.errorText:'launcher service did not answer');render();});
    }
    function receiveBridge(p){
        if(!useBridge(p))return false;
        closed=false;busy=false;sessionGeneration++;row=focus=start=0;
        snap=null;catalogue=null;rows=[model.catalogue(null,base),[],[]];notices=['Loading app catalogue…','Loading Webzy Home…','Loading Webzy Home…'];
        document.getElementById('bar').style.display='';document.getElementById('shade').style.display='';render();refresh();return true;
    }
    document.addEventListener('webOSLaunch',function(e){if(!bridgeToken)receiveBridge(e.detail||launchInfo());});
    document.addEventListener('webOSRelaunch',function(e){
        if(e.detail&&e.detail.preload)return;
        // The helper's authenticated handoff may follow the Home launch within
        // milliseconds. Never debounce that handoff as if it were a Home press.
        if(receiveBridge(e.detail||launchInfo()))return;
        var at=Date.now();if(at-lastRelaunch<250)return;lastRelaunch=at;
        if(bridgeToken&&!busy&&!closed)close();
    });
    render();if(bridgeToken)refresh();
})();
