/* SPDX-License-Identifier: GPL-3.0-or-later */
'use strict';
var WEBZY='io.github.comicox.webzy', BAR='dev.webzy.launcher', CARD='_WEBOS_WINDOW_TYPE_CARD';
function isHome(id){return ['com.webos.app.home','com.webos.app.fullhome','com.tvweb.home'].indexOf(id)>=0;}
function isInput(id){return /^com\.webos\.app\.(hdmi\d+|av\d*|component\d*|livetv|externalinput|displayport\d*|usbc\d*)$/.test(id);}
// SAM may deliver close before or after Home foreground, omit windowType,
// or leave a dismissed app suspended. A tracked card -> Home transition is
// an exit boundary with our Home key routed exclusively to the overlay.
function controller(io){
    var seenTv=false, armed=false, card='', lastCard='', closed='', wake=false, off=false, pending=null, stopped=false, intended='', attempts=0;
    function note(s){if(io.note)io.note(s);}
    function cancel(){if(pending!==null){io.cancel(pending);pending=null;}}
    function clear(){cancel();armed=false;card='';closed='';wake=false;intended='';attempts=0;}
    function enabled(){if(!io.enabled||io.enabled())return true;clear();seenTv=false;lastCard='';return false;}
    function blocked(s){note('Live TV return skipped: '+s);clear();}
    function inputState(){return io.selected();}
    function later(){
        if(pending!==null)return;
        pending=io.delay(function(){pending=null;if(stopped||off||!enabled()||(!wake&&(!armed||!closed)))return;
            try{
                if(!io.powerActive()){blocked('TV not active');return;}
                var selected=inputState();
                // No chosen input can be reported while an app is closing.
                // Only an already tracked TV departure may use that fallback;
                // wake still requires positive selection. Unknown is unsafe.
                if(selected!==true&&!(selected==='none'&&!wake&&armed)){blocked('Webzy input not selected');return;}
                var fg=io.foreground();
                if(io.overlayOpen()||fg===BAR||(fg===closed&&closed!==WEBZY)||!fg){retry('waiting for overlay/card transition');return;}
                if(!isHome(fg)&&fg!==WEBZY){blocked('another app is foreground');return;}
                if(!io.restore(fg)){retry('native command mailbox busy');return;}
                note('Live TV return requested');clear();
            }catch(e){retry('TV status or launch request failed');}
        },attempts===0?1200:800);
    }
    function retry(reason){if(++attempts<10)later();else blocked(reason);}
    function exitCard(id){if(armed&&card===id&&!closed){closed=id;note('Tracked app exited');later();}}
    function foreground(id){
        if(!id||id===BAR)return;
        if(isHome(id)){
            if(io.overlayOpen())return;
            if(armed&&card&&lastCard===card)exitCard(card);
            lastCard=id;return;
        }
        if(isInput(id)){if(armed||seenTv||io.dedicated()){note('External input selected; cancelling TV return');if(io.dedicated())io.suspend();}clear();seenTv=false;lastCard=id;return;}
        if(id===WEBZY){
            lastCard=id;
            if(armed&&card===WEBZY)return; // explicit full app/media session
            if(armed&&card&&card!==WEBZY){exitCard(card);return;}
            if(io.dedicated()){clear();seenTv=true;}
            return;
        }
        if(id===lastCard&&card===id&&!closed)return;
        lastCard=id;
        if(!armed&&(seenTv||intended===id||io.dedicated())){armed=true;note('Tracking departure from dedicated Live TV');}
        if(armed){cancel();closed='';wake=false;attempts=0;card=id;intended='';note('Tracking foreground app: '+(/^[a-zA-Z0-9._-]{1,128}$/.test(id)?id:'unknown'));if(io.dedicated())io.suspend();}
        seenTv=false;
    }
    function observe(){
        if(off||stopped||!enabled())return;
        try{
            // Actual foreground readback catches missing CARD event variants.
            // Do not mistake the overlay (or a modal) for another full app.
            if(io.overlayOpen())return;
            var fg=io.foreground();
            if(fg&&fg!==lastCard)foreground(fg);
            if(fg===WEBZY&&!armed&&!intended)seenTv=io.dedicated();
        }catch(e){note('Foreground readback unavailable');}
    }
    function event(r){
        if(stopped||off||!enabled()||!r||typeof r.appId!=='string')return;
        var id=r.appId;if(id===BAR)return;
        if(r.event==='foreground'&&r.windowType===CARD)foreground(id);
        else if(r.event==='foreground'&&!r.windowType){try{if(io.foreground()===id)foreground(id);}catch(e){note('Foreground event could not be confirmed');}}
        else if((r.event==='launch'||r.event==='relaunch')&&intended===id&&!armed){armed=true;card=id;intended='';note('Launcher app launch confirmed');}
        else if((r.event==='close'||r.event==='stop')&&id===card){if(r.reason==='powerOff'){clear();return;}exitCard(id);}
        else if(r.event==='launch'&&pending!==null&&!isHome(id)&&id!==WEBZY){cancel();closed='';wake=false;}
    }
    function power(r){
        if(stopped||!enabled()||!r)return;
        if(r.onOff==='off'||['Active Standby','Suspend','Power Off'].indexOf(r.state)>=0){
            if(!off){off=true;clear();seenTv=false;if(io.dedicated())io.suspend();}
        }else if(off&&r.state==='Active'&&r.onOff!=='off'){
            off=false;lastCard='';wake=true;later();
        }
    }
    return {event:event,power:power,observe:observe,stop:function(){stopped=true;clear();},
        departure:function(id){
            if(stopped||off||!enabled()||typeof id!=='string'||!id||id===WEBZY||id===BAR||isHome(id))return;
            if(isInput(id)){clear();seenTv=false;return;}
            // Capture before SAM can suspend/terminate the native process.
            if(seenTv||io.dedicated()){seenTv=true;intended=id;note('Launcher app departure captured');}
        },
        selection:function(action){
            if(!enabled())return;
            if(action==='liveService'){clear();seenTv=false;return;}
            if(action==='browse'||action==='open'){
                var returning=armed||seenTv||io.dedicated();clear();seenTv=false;
                if(returning){armed=true;card=WEBZY;lastCard=WEBZY;}
            }
        }};
}
module.exports={controller:controller,isHome:isHome,isInput:isInput};
