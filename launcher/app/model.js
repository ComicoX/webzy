/* SPDX-License-Identifier: GPL-3.0-or-later */
(function(root){
    'use strict';
    var WEBZY='io.github.comicox.webzy', BAR='dev.webzy.launcher';
    function validApp(id){return typeof id==='string' && /^[A-Za-z0-9][A-Za-z0-9._-]{0,127}$/.test(id);}
    function list(value){return Array.isArray(value)?value:[];}
    function text(value,fallback){return typeof value==='string'&&value?value.slice(0,512):fallback;}
    function catalogue(cat,base,liveReplacement){
        cat=cat||{};
        var out=[{name:'Webzy',action:'browse',icon:'icon.png',kind:'app'}];
        if(liveReplacement===true)out.unshift({name:'Live TV',action:'liveService',kind:'app'});
        var apps=Object.create(null),seen=Object.create(null),layout=cat.layout||{},hidden=layout.hidden||{};
        seen[WEBZY]=seen[BAR]=true;
        list(cat.apps).slice(0,500).forEach(function(a){if(a&&validApp(a.id))apps[a.id]=a;});
        var order=list(cat.order&&cat.order.app);if(!order.length)order=Object.keys(apps);
        order.slice(0,500).forEach(function(id){
            if(!validApp(id)||seen[id]||list(hidden.app).indexOf(id)>=0||list(layout.folder).indexOf(id)>=0)return;
            var a=apps[id];if(!a||a.hidden||a.folder)return;
            seen[id]=true;
            var icon=typeof a.icon==='string'&&/^\/(?!\/)[^\\\r\n]*$/.test(a.icon)?base+a.icon:'';
            out.push({name:text(a.title,id),id:id,icon:icon,kind:'app'});
        });
        // Devices are launched only by a real app ID or an explicit known HDMI port.
        // Unknown/CEC-only devices remain in the native Input selector.
        var devices=Object.create(null);list(cat.devices).slice(0,100).forEach(function(d){if(d&&typeof d.id==='string')devices[d.id]=d;});
        var devOrder=list(cat.order&&cat.order.dev);if(!devOrder.length)devOrder=Object.keys(devices);
        devOrder.slice(0,100).forEach(function(id){
            var d=devices[id];if(!d||d.hidden||list(hidden.dev).indexOf(id)>=0||(d.unused&&layout.hideUnused===true))return;
            var target=d.appId;
            if(d.tuner)target='com.webos.app.livetv';
            if(!target&&typeof d.input==='string'&&/^hdmi[1-9]$/.test(d.input))target='com.webos.app.'+d.input;
            // Avoid guessing a CEC route; the plain port is still available via LG Inputs.
            if(!validApp(target)||seen[target]||id==='MVPD_IP-'+WEBZY||d.uniqueId>0||d.deviceId||d.params)return;
            seen[target]=true;out.push({name:text(d.name||d.title,target),id:target,kind:'app'});
        });
        return out;
    }
    function media(snap,key){
        if(!snap||typeof snap.scope!=='string'||!snap.scope)return [];
        return list(snap[key]).slice(0,50).filter(function(i){return i&&typeof i.id==='string'&&/^(?:[0-9]{1,64}|e-[A-Za-z0-9_-]{1,64})$/.test(i.id);}).map(function(i){
            return {name:text(i.showTitle&&i.type==='episode'?i.showTitle:i.title,'Untitled'),sub:text(i.showTitle&&i.type==='episode'?i.title:(i.year?String(i.year):''),''),id:i.id,scope:snap.scope,action:'open',kind:'media',artwork:i.artwork,progress:key==='continueWatching'&&i.duration>0?Math.max(0,Math.min(1,i.offset/i.duration)):0};
        });
    }
    function move(row,focus,deltaRow,deltaFocus,rows){
        var next=Math.max(0,Math.min(2,row+deltaRow));
        return {row:next,focus:Math.max(0,Math.min(Math.max(0,rows[next].length-1),(next===row?focus:0)+deltaFocus))};
    }
    var model={catalogue:catalogue,media:media,move:move};
    if(typeof module!=='undefined'&&module.exports)module.exports=model;else root.WebzyBarModel=model;
})(this);
