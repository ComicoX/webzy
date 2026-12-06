/* SPDX-License-Identifier: GPL-3.0-or-later */
'use strict';
var fs = require('fs');
var path = require('path');
var crypto = require('crypto');
var constants = fs.constants || require('constants');
var APP = 'dev.webzy.launcher';
var MAX_JSON = 256 * 1024;
var MAX_IMAGE = 12 * 1024 * 1024;
var ID = /^(?:[0-9]{1,64}|e-[A-Za-z0-9_-]{1,64})$/;
var ART = /^[0-9a-f]{1,16}\.img$/;
function fail(text) { var e = new Error(text); e.safe = true; throw e; }
function ownDirectory(dir, owner) {
    var s = fs.lstatSync(dir);
    if (!s.isDirectory() || (s.mode & 511) !== 448 || (owner !== undefined && s.uid !== owner)) fail('Private cache permissions do not match Webzy.');
    return s;
}
function readFile(dir, name, owner, max, image) {
    // Never open arbitrary paths, links, devices or pipes, including a renamed file.
    if (!constants.O_NOFOLLOW || !constants.O_NONBLOCK) fail('Safe file access unavailable.');
    var file = path.join(dir, name);
    var fd = fs.openSync(file, constants.O_RDONLY | constants.O_NOFOLLOW | constants.O_NONBLOCK);
    try {
        var st = fs.fstatSync(fd);
        if (!st.isFile() || st.nlink !== 1) fail('Private cache entry is not a single regular file.');
        if (st.uid !== owner) fail('Private cache file owner mismatch.');
        // Artwork remains inside an owner-only directory; legacy files can
        // have read bits set. Never relax the strict JSON/mailbox policy.
        if (image) {
            // Repair only the opened, scoped, owner-matched image, never a
            // pathname or a linked file. A private directory still encloses it.
            if ((st.mode & 0o7022) !== 0) {
                try { fs.fchmodSync(fd, 0o600); } catch (e) { fail('Private artwork permissions could not be repaired.'); }
                if ((fs.fstatSync(fd).mode & 0o7022) !== 0) fail('Private artwork permission repair not confirmed.');
            }
        } else if ((st.mode & 0o7777) !== 0o600) fail('Private cache file permissions rejected (' + (st.mode & 0o7777).toString(8) + ').');
        if (st.size <= 0 || st.size > max) fail('Private cache file size out of bounds.');
        var b = Buffer.alloc(st.size + 1), total = 0;
        while (total < b.length) {
            var n = fs.readSync(fd, b, total, b.length - total, null);
            if (!n) break;
            total += n;
        }
        if (total !== st.size) fail('Cache changed while reading.');
        return b.slice(0, total);
    } finally { fs.closeSync(fd); }
}
function text(v, max) { return typeof v === 'string' ? v.slice(0, max) : ''; }
function number(v) { return typeof v === 'number' && isFinite(v) && v >= 0 ? Math.min(Math.floor(v), 9007199254740991) : 0; }
function row(items) {
    if (!Array.isArray(items)) return [];
    var out = [];
    items.slice(0, 50).forEach(function (item) {
        if (!item || typeof item.id !== 'string' || !ID.test(item.id) || ['movie', 'show', 'episode', 'season'].indexOf(item.type) < 0) return;
        out.push({id:item.id,type:item.type,title:text(item.title,512),showTitle:text(item.showTitle,512),year:number(item.year),duration:number(item.duration),offset:number(item.offset),addedAt:number(item.addedAt),artwork:typeof item.artwork === 'string' && ART.test(item.artwork) ? item.artwork : ''});
    });
    return out;
}
function createBridge(dir, now) {
    now = now || function () { return Math.floor(Date.now()/1000); };
    function liveConfigured(){
        try{var owner=ownDirectory(dir).uid, r=JSON.parse(readFile(dir,'launcher-live-setup.json',owner,2048).toString('utf8'));
            return !!(r&&typeof r.scope==='string'&&r.scope.length>0&&r.scope.length<=512&&typeof r.account==='string'&&r.available===true);
        }catch(e){return false;}
    }
    function liveEnabled(){try{return liveConfigured()&&readFile(dir,'launcher-mode',ownDirectory(dir).uid,8).toString('utf8')==='on';}catch(e){return false;}}
    function snapshot() {
        var owner = ownDirectory(dir).uid;
        var raw;
        try { raw = JSON.parse(readFile(dir, 'glasshouse-home.json', owner, MAX_JSON).toString('utf8')); }
        catch (e) { if (e.code === 'ENOENT') return {scope:'',continueWatching:[],recentlyAdded:[],liveReplacement:liveEnabled()}; throw e; }
        if (!raw || raw.version !== 1 || typeof raw.scope !== 'string' || !raw.scope || raw.scope.length > 512) fail('Incompatible Home snapshot.');
        // If Webzy is changing identity, do not expose a previously published scope.
        try {
            var status = JSON.parse(readFile(dir, 'glasshouse-status.json', owner, 8192).toString('utf8'));
            if (status.version !== 1 || !status.ready || status.scope !== raw.scope) return {scope:'',continueWatching:[],recentlyAdded:[],liveReplacement:liveEnabled()};
        } catch (e) { if (e.code !== 'ENOENT') throw e; }
        return {scope:raw.scope,liveReplacement:liveEnabled(),updated:number(raw.updated),continueWatching:row(raw.continueWatching),recentlyAdded:row(raw.recentlyAdded)};
    }
    function artwork(p) {
        var snap = snapshot();
        if (!snap.scope || p.scope !== snap.scope || typeof p.key !== 'string' || !ART.test(p.key) || !snap.continueWatching.concat(snap.recentlyAdded).some(function(i){return i.artwork === p.key;})) fail('Artwork is not in the current snapshot.');
        var owner = ownDirectory(dir).uid, artDir = path.join(dir, 'artwork-cache');
        ownDirectory(artDir, owner);
        var b = readFile(artDir, p.key, owner, MAX_IMAGE, true), mime = '';
        if (b.length >= 3 && b[0] === 255 && b[1] === 216 && b[2] === 255) mime = 'image/jpeg';
        else if (b.length >= 8 && b.slice(0,8).toString('hex') === '89504e470d0a1a0a') mime = 'image/png';
        else if (b.length >= 12 && b.slice(0,4).toString('ascii') === 'RIFF' && b.slice(8,12).toString('ascii') === 'WEBP') mime = 'image/webp';
        if (!mime) fail('Unsupported cached image.');
        return {image:b,mime:mime};
    }
    var suspendRequest="";
    function queue(p, internal) {
        var owner = ownDirectory(dir).uid;
        if (['browse','liveService','open'].indexOf(p.action) < 0 && !(internal && p.action==='suspendLive')) fail('Unsupported launcher action.');
        if(p.action==='liveService'&&!liveEnabled())fail('Live TV replacement is disabled or not configured.');
        var time = now(), id = crypto.randomBytes(16).toString('hex');
        var cmd = {version:1,expires:time+(p.action==='suspendLive'?15:45),requestId:id,action:p.action};
        if (p.action === 'open') {
            var snap = snapshot();
            if (!snap.scope || p.scope !== snap.scope || typeof p.id !== 'string' || !ID.test(p.id) || !snap.continueWatching.concat(snap.recentlyAdded).some(function(i){return i.id===p.id;})) fail('Media no longer belongs to the current Home. Reopen the bar.');
            cmd.scope=snap.scope; cmd.id=p.id;
        }
        var target = path.join(dir,'glasshouse-command.json'), temp = path.join(dir,'.launcher-' + id);
        // Only clear expired commands that belong to this same private mailbox.
        try {
            var existing = JSON.parse(readFile(dir,'glasshouse-command.json',owner,4096).toString('utf8'));
            var ownSuspend=existing&&existing.action==='suspendLive'&&existing.requestId===suspendRequest&&p.action!=='suspendLive';
            if (!existing || existing.version !== 1 || typeof existing.expires !== 'number' || (existing.expires >= time&&!ownSuspend)) fail('Webzy has a pending launcher request. Try again shortly.');
            try { fs.unlinkSync(target); } catch (e) { if (e.code !== 'ENOENT') throw e; }
        } catch (e) { if (e.code !== 'ENOENT') throw e; }
        var fd = fs.openSync(temp,'wx',384);
        try {
            if (fs.fstatSync(fd).uid !== owner) fs.fchownSync(fd,owner,ownDirectory(dir).gid);
            fs.fchmodSync(fd,384);
            fs.writeFileSync(fd,JSON.stringify(cmd));
            fs.closeSync(fd); fd=-1;
            // Atomic create without clobbering another producer's outstanding request.
            fs.linkSync(temp,target);
        } finally { if (fd >= 0) fs.closeSync(fd); fs.unlinkSync(temp); }
        if(p.action==='suspendLive')suspendRequest=id;
        return {requestId:id};
    }
    function status(){
        try{return JSON.parse(readFile(dir,'glasshouse-status.json',ownDirectory(dir).uid,8192).toString('utf8'));}catch(e){return {};}
    }
    function dispatch(sender, method, payload) {
        if (sender !== APP) return {returnValue:false,errorText:'Unauthorized launcher caller.'};
        try {
            var data;
            if (method === 'snapshot') data = snapshot();
            else if (method === 'artwork') data = artwork(payload || {});
            else if (method === 'queue') data = queue(payload || {});
            else fail('Unknown launcher method.');
            data.returnValue=true; return data;
        } catch (e) {
            // Never disclose absolute paths, credentials or other internal exception details.
            return {returnValue:false,errorText:e.code ? 'Private Webzy cache unavailable (' + e.code + ').' : (e.safe ? e.message : 'Invalid or unavailable Webzy cache.')};
        }
    }
    dispatch.status=status;
    dispatch.liveConfigured=liveConfigured;dispatch.liveEnabled=liveEnabled;
    dispatch.suspend=function(){try{return !!queue({action:'suspendLive'},true);}catch(e){return false;}};
    dispatch.restore=function(){try{return queue({action:'liveService'},true).requestId;}catch(e){return '';}};
    dispatch.cancelRestore=function(id){try{var owner=ownDirectory(dir).uid, r=JSON.parse(readFile(dir,'glasshouse-command.json',owner,4096).toString('utf8'));if(r.action==='liveService'&&r.requestId===id)fs.unlinkSync(path.join(dir,'glasshouse-command.json'));}catch(e){}};
    dispatch.diagnostics=function(){
        var snap=snapshot(), result={snapshotAvailable:!!snap.scope,rows:{}};
        ['continueWatching','recentlyAdded'].forEach(function(name){
            var items=snap[name].slice(0,5), counts={cards:snap[name].length,checked:items.length,keys:0,readable:0,errors:{},formats:{}};
            items.forEach(function(i){if(!i.artwork){counts.errors.noKey=(counts.errors.noKey||0)+1;return;}counts.keys++;
                var r=dispatch(APP,'artwork',{scope:snap.scope,key:i.artwork});
                if(r.returnValue){counts.readable++;counts.formats[r.mime]=(counts.formats[r.mime]||0)+1;}
                else{var message=r.errorText;counts.errors[message]=(counts.errors[message]||0)+1;}
            });result.rows[name]=counts;
        });return result;
    };
    return dispatch;
}
// Public integration surface for an explicitly trusted TV-local host adapter.
// This is not a web service, and does not authorize an arbitrary web app.
createBridge.mediaProvider=function(dir){
    var bridge=createBridge(dir);
    return Object.freeze({
        protocol:1,
        snapshot:function(){var r=bridge(APP,'snapshot',{});if(r.returnValue)delete r.liveReplacement;return r;},
        artwork:function(scope,key){return bridge(APP,'artwork',{scope:scope,key:key});},
        open:function(scope,id){return bridge(APP,'queue',{action:'open',scope:scope,id:id});}
    });
};
module.exports = createBridge;

if(require.main===module){try{console.log(JSON.stringify(createBridge('/media/developer/temp/io.github.comicox.webzy-config').diagnostics(),null,2));}catch(e){console.error('Unable to inspect private Webzy artwork cache.');process.exitCode=1;}}
