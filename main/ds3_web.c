/*
 * Cardputer-SixAxis HTTP + WebSocket Server
 *
 * - AP Setup Mode (/ and /wifi): scans 2.4 GHz Wi-Fi (WPA2/WPA3) and saves creds
 * - STA Mode (/): hosts a low-latency WebSocket DualShock 3 Gamepad Bridge
 *     * Captures any controller via browser Gamepad API (DualSense, DS4, Xbox, etc.)
 *     * 10-byte binary WS frames -> 250 Hz controller state with full analog sticks & triggers
 *     * Includes on-screen PS/Select/Start/Face buttons (great for PS button!)
 *     * Pushes USB/Player LED/Rumble status back to the browser
 */

#include "ds3_web.h"
#include "ds3_wifi.h"
#include "ds3_usb.h"
#include "ds3_state.h"

#include <string.h>
#include <stdio.h>
#include <stdlib.h>

#include "esp_log.h"
#include "esp_timer.h"
#include "esp_http_server.h"
#include "lwip/sockets.h"

static const char *TAG = "ds3_web";
static httpd_handle_t s_server = NULL;
static volatile int s_ws_clients = 0;
static volatile int s_ws_fd = -1;
static volatile bool s_push_queued = false;
static uint64_t s_last_push_us = 0;

// ---- Wi-Fi Setup Portal HTML ----
static const char s_setup_html[] =
"<!DOCTYPE html><html><head><meta charset=utf-8>"
"<meta name=viewport content='width=device-width,initial-scale=1'>"
"<title>PocketPad-ADV Wi-Fi Setup</title>"
"<style>"
"body{font-family:system-ui,sans-serif;background:#0b1020;color:#e6edf7;margin:0;padding:18px;max-width:480px;margin-inline:auto}"
"h1{font-size:20px;margin:0 0 6px;color:#5eead4}p{color:#94a3b8;font-size:13px;margin:0 0 14px}"
".card{background:#131b31;border:1px solid #243252;border-radius:12px;padding:14px;margin-bottom:14px}"
"button,input{width:100%;box-sizing:border-box;padding:11px;border-radius:8px;border:1px solid #334155;font-size:15px}"
"input{background:#0b1020;color:#fff;margin-bottom:10px}"
"button{background:#2563eb;color:#fff;border:0;font-weight:600;cursor:pointer}"
"button.sec{background:#1e293b;margin-bottom:10px}"
".net{display:flex;justify-content:space-between;align-items:center;padding:10px;border-radius:8px;background:#0f172a;margin-bottom:6px;cursor:pointer;border:1px solid transparent}"
".net:hover,.net.sel{border-color:#38bdf8;background:#172554}"
".meta{font-size:12px;color:#94a3b8}"
"#msg{margin-top:10px;font-size:13px;color:#38bdf8;min-height:18px}"
"</style></head><body>"
"<h1>PocketPad-ADV</h1>"
"<p>Pick your 2.4 GHz Wi-Fi network (WPA2 / WPA3 supported). Once connected, this setup AP turns off and the Cardputer displays its LAN IP.</p>"
"<div class=card>"
"<button class=sec onclick='scan()'>Scan 2.4 GHz Networks</button>"
"<div id=list><div class=meta>Scanning...</div></div>"
"</div>"
"<div class=card>"
"<input id=ssid placeholder='Wi-Fi Network Name (SSID)'>"
"<input id=pass type=password placeholder='Password (leave blank if open)'>"
"<button onclick='connect()'>Save &amp; Connect</button>"
"<div id=msg></div>"
"</div>"
"<script>"
"async function scan(){"
" const l=document.getElementById('list');l.innerHTML='<div class=meta>Scanning...</div>';"
" try{"
"  const r=await fetch('/api/scan');const nets=await r.json();"
"  if(!nets.length){l.innerHTML='<div class=meta>No 2.4 GHz networks found.</div>';return;}"
"  l.innerHTML='';"
"  nets.forEach(n=>{"
"   const d=document.createElement('div');d.className='net';"
"   d.innerHTML='<span>'+n.ssid+'</span><span class=meta>'+n.auth+' &middot; '+n.rssi+' dBm</span>';"
"   d.onclick=()=>{document.getElementById('ssid').value=n.ssid;document.querySelectorAll('.net').forEach(x=>x.classList.remove('sel'));d.classList.add('sel');document.getElementById('pass').focus();};"
"   l.appendChild(d);"
"  });"
" }catch(e){l.innerHTML='<div class=meta>Scan error. Tap Scan again.</div>';}"
"}"
"async function connect(){"
" const ssid=document.getElementById('ssid').value.trim();"
" const pass=document.getElementById('pass').value;"
" const m=document.getElementById('msg');"
" if(!ssid){m.textContent='Select or type a Wi-Fi SSID first.';return;}"
" m.textContent='Saving & connecting...';"
" try{"
"  const r=await fetch('/api/connect',{method:'POST',headers:{'Content-Type':'application/json'},body:JSON.stringify({ssid,pass})});"
"  if(r.ok){m.textContent='Saved! Switching to '+ssid+' — check the Cardputer LCD for its new IP, then open http://<IP>/ on your normal Wi-Fi.';}"
"  else{m.textContent='Failed to save credentials.';}"
" }catch(e){m.textContent='Sent! Check Cardputer LCD for its new IP.';}"
"}"
"scan();"
"</script></body></html>";

// ---- STA DualShock 3 Web Gamepad Bridge HTML ----
static const char s_pad_html[] =
"<!DOCTYPE html><html><head><meta charset=utf-8>"
"<meta name=viewport content='width=device-width,initial-scale=1,user-scalable=no'>"
"<title>PocketPad-ADV Controller</title>"
"<style>"
"body{font-family:system-ui,sans-serif;background:#090d1a;color:#e6edf7;margin:0;padding:14px;max-width:560px;margin-inline:auto;touch-action:manipulation;user-select:none}"
".top{display:flex;justify-content:space-between;align-items:center;margin-bottom:10px}"
"h1{font-size:18px;margin:0;color:#38bdf8}"
"a.cfg{color:#94a3b8;font-size:12px;text-decoration:none;border:1px solid #334155;padding:5px 9px;border-radius:7px}"
".bar{display:flex;gap:8px;flex-wrap:wrap;margin-bottom:12px}"
".pill{background:#131b31;border:1px solid #243252;padding:5px 10px;border-radius:8px;font-size:12px}"
".ok{border-color:#22c55e;color:#4ade80}.bad{border-color:#ef4444;color:#f87171}"
".leds{display:flex;gap:4px;align-items:center}"
".led{width:22px;height:18px;border-radius:4px;background:#1e293b;color:#64748b;display:flex;align-items:center;justify-content:center;font-size:11px;font-weight:700}"
".led.on{background:#dc2626;color:#fff}"
".card{background:#11182c;border:1px solid #1e293b;border-radius:12px;padding:12px;margin-bottom:12px}"
".gname{font-size:13px;color:#cbd5e1;margin-bottom:4px}.gsub{font-size:11px;color:#64748b}"
".grid{display:grid;grid-template-columns:repeat(3,1fr);gap:8px;margin-top:8px}"
".btn{background:#1e293b;border:1px solid #334155;color:#e2e8f0;padding:14px 6px;border-radius:10px;font-size:14px;font-weight:700;text-align:center;cursor:pointer}"
".btn:active,.btn.on{background:#2563eb;border-color:#60a5fa;color:#fff}"
".btn.ps{background:#7f1d1d;border-color:#ef4444;color:#fecaca}.btn.ps:active,.btn.ps.on{background:#dc2626;color:#fff}"
".row2{display:grid;grid-template-columns:1fr 1fr;gap:8px;margin-top:8px}"
".dpad{display:grid;grid-template-columns:repeat(3,1fr);gap:6px}"
".sticks{display:flex;justify-content:space-around;font-size:12px;color:#94a3b8;margin-top:8px;font-family:monospace}"
"</style></head><body>"
"<div class=top><h1>PocketPad-ADV</h1><div style='display:flex;gap:6px'><a class=cfg href='#' id=mbtn onclick='toggleMode();return false'>Mode: --</a><a class=cfg href=/wifi>Wi-Fi</a></div></div>"
"<div class=bar>"
"<div id=ws class='pill bad'>WS: Connecting</div>"
"<div id=usb class='pill bad'>PS3 USB: --</div>"
"<div class=leds><div class=led id=p1>P1</div><div class=led id=p2>P2</div><div class=led id=p3>P3</div><div class=led id=p4>P4</div></div>"
"<div id=hz class=pill>0 Hz</div>"
"</div>"
"<div class=card>"
"<div class=gname id=gname>Press any button on your paired controller (DualSense / DS4 / Xbox)</div>"
"<div class=gsub id=gsub>Browser Gamepad API streams directly over LAN WebSocket</div>"
"<div class=sticks><span id=ls>L: 128,128</span><span id=rs>R: 128,128</span><span id=tr>L2:0 R2:0</span></div>"
"<div style='display:flex;justify-content:space-between;align-items:center;gap:8px;margin-top:8px'>"
"<span id=imust style='font-size:11px;color:#94a3b8;font-family:monospace'>Sixaxis Gyro: Off</span>"
"<a class=cfg href='#' id=gbtn onclick='enableGyro();return false'>Enable Gyro (DS5/DS4)</a>"
"</div>"
"</div>"
"<div class=card>"
"<div class=grid>"
"<div class=btn data-b='0'>SELECT</div>"
"<div class='btn ps' data-b='16'>PS</div>"
"<div class=btn data-b='3'>START</div>"
"</div>"
"<div class=row2>"
"<div class=dpad>"
"<div></div><div class=btn data-b='4'>&uarr;</div><div></div>"
"<div class=btn data-b='7'>&larr;</div><div class=btn data-b='6'>&darr;</div><div class=btn data-b='5'>&rarr;</div>"
"</div>"
"<div class=dpad>"
"<div></div><div class=btn data-b='12'>&Delta;</div><div></div>"
"<div class=btn data-b='15'>&#9633;</div><div class=btn data-b='14'>&times;</div><div class=btn data-b='13'>&#9675;</div>"
"</div>"
"</div>"
"<div class=grid style='grid-template-columns:repeat(4,1fr);margin-top:8px'>"
"<div class=btn data-b='10'>L1</div><div class=btn data-b='8'>L2</div><div class=btn data-b='9'>R2</div><div class=btn data-b='11'>R1</div>"
"</div>"
"</div>"
"<script>"
"let ws=null,touchMask=0,txCount=0,lastSent=0,pingSent=0,lastGpId='';"
"let imuActive=false,imuAx=512,imuAy=512,imuAz=399,imuGz=512,hidDev=null;"
"const lastBuf=new Uint8Array(18),curBuf=new Uint8Array(18);"
"const elWs=document.getElementById('ws'),elUsb=document.getElementById('usb'),elHz=document.getElementById('hz'),elMode=document.getElementById('mbtn');"
"const elImu=document.getElementById('imust'),elGbtn=document.getElementById('gbtn');"
"let curMode='ps3';"
"async function loadMode(){try{const r=await fetch('/api/status');const j=await r.json();curMode=j.mode||'ps3';elMode.textContent=curMode==='x360'?'Xbox 360':'PS3 DS3';}catch(e){}}"
"async function toggleMode(){const next=curMode==='x360'?'ps3':'x360';if(!confirm('Switch USB mode to '+(next==='x360'?'Xbox 360 (XInput + XSM3)':'PS3 DualShock 3')+' and reboot Cardputer?'))return;elMode.textContent='Rebooting...';try{await fetch('/api/mode',{method:'POST',headers:{'Content-Type':'application/json'},body:JSON.stringify({mode:next})});}catch(e){}setTimeout(()=>location.reload(),3500);}"
"loadMode();"
"const elGn=document.getElementById('gname'),elLs=document.getElementById('ls'),elRs=document.getElementById('rs'),elTr=document.getElementById('tr');"
"function connectWS(){"
" const proto=location.protocol==='https:'?'wss':'ws';"
" ws=new WebSocket(proto+'://'+location.host+'/ws');"
" ws.binaryType='arraybuffer';"
" ws.onopen=()=>{elWs.textContent='WS: Connected';elWs.className='pill ok';};"
" ws.onclose=()=>{elWs.textContent='WS: Reconnecting';elWs.className='pill bad';setTimeout(connectWS,1000);};"
" ws.onmessage=(ev)=>{"
"  const d=new Uint8Array(ev.data);"
"  if(d.length>=4 && d[0]===0x44){"
"   if(pingSent>0){const rtt=Math.round(performance.now()-pingSent);elWs.textContent='WS: '+rtt+' ms';pingSent=0;}"
"   const u=(d[1]&1)!==0;elUsb.textContent=u?'PS3 USB: OK':'PS3 USB: NO';elUsb.className='pill '+(u?'ok':'bad');"
"   for(let i=0;i<4;i++) document.getElementById('p'+(i+1)).classList.toggle('on',(d[2]&(1<<i))!==0);"
"   tryRumble(d[3]/255,(d.length>=5?d[4]:0)/255);"
"  }"
" };"
"}"
"function tryRumble(strong,weak){"
" const gps=navigator.getGamepads?navigator.getGamepads():[];"
" for(const g of gps){if(g&&g.vibrationActuator){if(strong<=0&&weak<=0){if(g.vibrationActuator.reset)g.vibrationActuator.reset().catch(()=>{});}else if(g.vibrationActuator.playEffect){g.vibrationActuator.playEffect('dual-rumble',{duration:300,strongMagnitude:strong,weakMagnitude:weak}).catch(()=>{});}break;}}"
"}"
"document.querySelectorAll('.btn[data-b]').forEach(el=>{"
" const bit=1<<parseInt(el.dataset.b,10);"
" const dn=(e)=>{e.preventDefault();touchMask|=bit;el.classList.add('on');poll();};"
" const up=(e)=>{e.preventDefault();touchMask&=~bit;el.classList.remove('on');poll();};"
" el.addEventListener('pointerdown',dn);el.addEventListener('pointerup',up);"
" el.addEventListener('pointerleave',up);el.addEventListener('pointercancel',up);"
"});"
"function clamp255(v){return Math.max(0,Math.min(255,Math.round(v)));}"
"function clamp10(v){return Math.max(0,Math.min(1023,Math.round(v)));}"
"function mapStick(x,y){"
" const mag=Math.hypot(x,y),dz=0.08;"
" if(mag<dz) return [128,128];"
" const norm=Math.min(1,(mag-dz)/(0.92-dz));"
" const sx=(x/mag)*norm,sy=(y/mag)*norm;"
" const ma=Math.max(Math.abs(sx),Math.abs(sy));"
" const boost=ma>0.001?Math.min(1.28,norm/ma):1;"
" const f=1+(boost-1)*0.7;"
" const ox=Math.max(-1,Math.min(1,sx*f)),oy=Math.max(-1,Math.min(1,sy*f));"
" return [clamp255((ox+1)*127.5),clamp255((oy+1)*127.5)];"
"}"
"async function enableGyro(){"
" if(navigator.hid){"
"  try{"
"   const devs=await navigator.hid.requestDevice({filters:["
"    {vendorId:0x054c,productId:0x0ce6},{vendorId:0x054c,productId:0x0df2},"
"    {vendorId:0x054c,productId:0x05c4},{vendorId:0x054c,productId:0x09cc}"
"   ]});"
"   if(!devs.length) return;"
"   if(hidDev&&hidDev.opened){try{await hidDev.close();}catch(e){}}"
"   hidDev=devs[0];"
"   if(!hidDev.opened) await hidDev.open();"
"   const isDS5=(hidDev.productId===0x0ce6||hidDev.productId===0x0df2);"
"   try{await hidDev.receiveFeatureReport(isDS5?0x05:0x02);}catch(e){}"
"   hidDev.oninputreport=(e)=>{"
"    const d=e.data,rid=e.reportId,len=d.byteLength;"
"    let go=-1,ao=-1;"
"    if(isDS5){if(rid===0x01&&len>=27){go=15;ao=21;}else if(rid===0x31&&len>=28){go=16;ao=22;}}"
"    else{if(rid===0x01&&len>=24){go=12;ao=18;}else if(rid===0x11&&len>=26){go=14;ao=20;}}"
"    if(go<0) return;"
"    const gy=d.getInt16(go+2,true);"
"    const ax=d.getInt16(ao,true),ay=d.getInt16(ao+2,true),az=d.getInt16(ao+4,true);"
"    imuAx=clamp10(512+(ax*113)/8192);"
"    imuAy=clamp10(512-(az*113)/8192);"
"    imuAz=clamp10(512-(ay*113)/8192);"
"    imuGz=clamp10(512+gy/12);"
"    imuActive=true;"
"   };"
"   elGbtn.textContent='Gyro: '+(isDS5?'DS5':'DS4')+' OK';"
"   elImu.textContent='Sixaxis Gyro: Active ('+(isDS5?'DualSense':'DS4')+')';"
"   return;"
"  }catch(err){elImu.textContent='WebHID error: '+err.message;return;}"
" }"
" if(window.DeviceMotionEvent&&navigator.maxTouchPoints>0){"
"  try{"
"   if(typeof DeviceMotionEvent.requestPermission==='function'){"
"    const p=await DeviceMotionEvent.requestPermission();if(p!=='granted')return;"
"   }"
"   window.addEventListener('devicemotion',(ev)=>{"
"    const a=ev.accelerationIncludingGravity,r=ev.rotationRate;"
"    if(a&&a.x!==null){"
"     imuAx=clamp10(512+(a.x/9.81)*113);"
"     imuAy=clamp10(512+(a.y/9.81)*113);"
"     imuAz=clamp10(512-(a.z/9.81)*113);"
"     if(r&&r.alpha!==null) imuGz=clamp10(512+r.alpha*1.37);"
"     imuActive=true;"
"    }"
"   });"
"   elGbtn.textContent='Gyro: Phone OK';elImu.textContent='Sixaxis Gyro: Phone Motion';return;"
"  }catch(e){}"
" }"
" elImu.textContent='WebHID needs chrome://flags/#unsafely-treat-insecure-origin-as-secure -> '+location.origin;"
"}"
"function poll(){"
" const gps=navigator.getGamepads?navigator.getGamepads():[];"
" let gp=null;for(const g of gps){if(g&&g.connected){gp=g;break;}}"
" let mask=touchMask,lx=128,ly=128,rx=128,ry=128,l2=0,r2=0;"
" if(gp){"
"  if(gp.id!==lastGpId){lastGpId=gp.id;elGn.textContent='Connected: '+gp.id;}"
"  const b=gp.buttons;"
"  const P=(i)=>b[i]&&(b[i].pressed||b[i].value>0.5);"
"  if(P(8)) mask|=1<<0;"
"  if(P(10)) mask|=1<<1;"
"  if(P(11)) mask|=1<<2;"
"  if(P(9)) mask|=1<<3;"
"  if(P(12)) mask|=1<<4;"
"  if(P(15)) mask|=1<<5;"
"  if(P(13)) mask|=1<<6;"
"  if(P(14)) mask|=1<<7;"
"  l2=b[6]?clamp255(b[6].value*255):0; if(l2>5) mask|=1<<8;"
"  r2=b[7]?clamp255(b[7].value*255):0; if(r2>5) mask|=1<<9;"
"  if(P(4)) mask|=1<<10;"
"  if(P(5)) mask|=1<<11;"
"  if(P(3)) mask|=1<<12;"
"  if(P(1)) mask|=1<<13;"
"  if(P(0)) mask|=1<<14;"
"  if(P(2)) mask|=1<<15;"
"  if(P(16)) mask|=1<<16;"
"  if(gp.axes.length>=4){[lx,ly]=mapStick(gp.axes[0],gp.axes[1]);[rx,ry]=mapStick(gp.axes[2],gp.axes[3]);}"
" }"
" if((touchMask&(1<<8))&&l2===0) l2=255;"
" if((touchMask&(1<<9))&&r2===0) r2=255;"
" curBuf[0]=0x53;curBuf[1]=mask&0xFF;curBuf[2]=(mask>>8)&0xFF;curBuf[3]=(mask>>16)&0x01;"
" curBuf[4]=lx;curBuf[5]=ly;curBuf[6]=rx;curBuf[7]=ry;curBuf[8]=l2;curBuf[9]=r2;"
" curBuf[10]=imuAx&0xFF;curBuf[11]=(imuAx>>8)&0x03;"
" curBuf[12]=imuAy&0xFF;curBuf[13]=(imuAy>>8)&0x03;"
" curBuf[14]=imuAz&0xFF;curBuf[15]=(imuAz>>8)&0x03;"
" curBuf[16]=imuGz&0xFF;curBuf[17]=(imuGz>>8)&0x03;"
" const btnChanged=(curBuf[1]!==lastBuf[1])||(curBuf[2]!==lastBuf[2])||(curBuf[3]!==lastBuf[3]);"
" const stickEdge=((Math.abs(lx-128)>=64)!==(Math.abs(lastBuf[4]-128)>=64))||"
"  ((Math.abs(ly-128)>=64)!==(Math.abs(lastBuf[5]-128)>=64))||"
"  ((lx===128&&ly===128)!==(lastBuf[4]===128&&lastBuf[5]===128));"
" let anyChanged=btnChanged||stickEdge;"
" if(!anyChanged){for(let i=4;i<10;i++) if(curBuf[i]!==lastBuf[i]){anyChanged=true;break;}}"
" if(!anyChanged&&imuActive){"
"  const oAx=lastBuf[10]|(lastBuf[11]<<8),oAy=lastBuf[12]|(lastBuf[13]<<8),oAz=lastBuf[14]|(lastBuf[15]<<8),oGz=lastBuf[16]|(lastBuf[17]<<8);"
"  if(Math.abs(imuAx-oAx)>=2||Math.abs(imuAy-oAy)>=2||Math.abs(imuAz-oAz)>=2||Math.abs(imuGz-oGz)>=2) anyChanged=true;"
" }"
" const now=performance.now();"
" const keepalive=(now-lastSent)>=40;"
" if(ws&&ws.readyState===1&&(anyChanged||keepalive)){"
"  const lim=(btnChanged||stickEdge)?512:256;"
"  if(ws.bufferedAmount<=lim){"
"   ws.send(curBuf);lastBuf.set(curBuf);lastSent=now;txCount++;"
"  }"
" }"
"}"
"let uiLx=-1,uiLy=-1,uiRx=-1,uiRy=-1,uiL2=-1,uiR2=-1,uiImuTick=0;"
"function uiLoop(){"
" if(curBuf[4]!==uiLx||curBuf[5]!==uiLy){uiLx=curBuf[4];uiLy=curBuf[5];elLs.textContent='L:'+uiLx+','+uiLy;}"
" if(curBuf[6]!==uiRx||curBuf[7]!==uiRy){uiRx=curBuf[6];uiRy=curBuf[7];elRs.textContent='R:'+uiRx+','+uiRy;}"
" if(curBuf[8]!==uiL2||curBuf[9]!==uiR2){uiL2=curBuf[8];uiR2=curBuf[9];elTr.textContent='L2:'+uiL2+' R2:'+uiR2;}"
" if(imuActive&&((++uiImuTick)&3)===0){elImu.textContent='Sixaxis X:'+imuAx+' Y:'+imuAy+' Z:'+imuAz+' G:'+imuGz;}"
" requestAnimationFrame(uiLoop);"
"}"
"setInterval(poll,4);"
"setInterval(()=>{elHz.textContent=txCount+' Hz';txCount=0;if(ws&&ws.readyState===1&&ws.bufferedAmount<=32){pingSent=performance.now();ws.send(new Uint8Array([0x50]));}},1000);"
"requestAnimationFrame(uiLoop);"
"connectWS();"
"</script></body></html>";

static esp_err_t handle_root(httpd_req_t *req)
{
    ds3_net_status_t ns;
    ds3_wifi_get_status(&ns);
    httpd_resp_set_type(req, "text/html; charset=utf-8");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    if (ns.state == DS3_WIFI_AP_SETUP) {
        return httpd_resp_send(req, s_setup_html, HTTPD_RESP_USE_STRLEN);
    }
    return httpd_resp_send(req, s_pad_html, HTTPD_RESP_USE_STRLEN);
}

static esp_err_t handle_wifi_page(httpd_req_t *req)
{
    httpd_resp_set_type(req, "text/html; charset=utf-8");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    return httpd_resp_send(req, s_setup_html, HTTPD_RESP_USE_STRLEN);
}

static esp_err_t handle_scan(httpd_req_t *req)
{
    char *json = (char *)malloc(2048);
    if (!json) {
        return httpd_resp_send_500(req);
    }
    size_t n = ds3_wifi_scan_json(json, 2048);
    httpd_resp_set_type(req, "application/json");
    esp_err_t err = httpd_resp_send(req, json, n);
    free(json);
    return err;
}

static esp_err_t handle_status(httpd_req_t *req)
{
    ds3_net_status_t ns;
    ds3_host_status_t hs;
    ds3_wifi_get_status(&ns);
    ds3_usb_get_host_status(&hs);

    char out[320];
    int n = snprintf(out, sizeof(out),
                     "{\"state\":%d,\"mode\":\"%s\",\"ip\":\"%s\",\"ssid\":\"%s\",\"usb\":%s,\"leds\":%u,\"rumble\":%u,\"rumble_small\":%u,\"batt\":%u,\"charging\":%s}",
                     (int)ns.state,
                     ds3_usb_get_mode() == DS3_USB_MODE_XBOX360 ? "x360" : "ps3",
                     ns.ip, ns.ssid,
                     (hs.usb_mounted && !hs.usb_suspended) ? "true" : "false",
                     hs.player_leds, hs.rumble_large, hs.rumble_small,
                     hs.battery_pct, hs.battery_charging ? "true" : "false");
    httpd_resp_set_type(req, "application/json");
    return httpd_resp_send(req, out, n);
}

static esp_err_t handle_mode(httpd_req_t *req)
{
    int len = req->content_len;
    if (len <= 0 || len > 128) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Bad body");
    }
    char body[129];
    int got = httpd_req_recv(req, body, len);
    if (got <= 0) {
        return httpd_resp_send_500(req);
    }
    body[got] = '\0';

    ds3_usb_mode_t next = (strstr(body, "x360") != NULL) ? DS3_USB_MODE_XBOX360 : DS3_USB_MODE_PS3;
    ds3_usb_switch_mode_and_reboot(next);

    httpd_resp_set_type(req, "application/json");
    return httpd_resp_sendstr(req, "{\"ok\":true}");
}

// Minimal JSON string field extractor for {"ssid":"...","pass":"..."}
static bool json_get_str(const char *body, const char *key, char *out, size_t out_len)
{
    char pat[32];
    snprintf(pat, sizeof(pat), "\"%s\"", key);
    const char *p = strstr(body, pat);
    if (!p) return false;
    p = strchr(p + strlen(pat), ':');
    if (!p) return false;
    p++;
    while (*p == ' ' || *p == '\t') p++;
    if (*p != '"') return false;
    p++;
    size_t j = 0;
    while (*p && *p != '"' && j + 1 < out_len) {
        if (*p == '\\' && p[1]) {
            p++;
        }
        out[j++] = *p++;
    }
    out[j] = '\0';
    return true;
}

static esp_err_t handle_connect(httpd_req_t *req)
{
    int len = req->content_len;
    if (len <= 0 || len > 512) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Bad body");
    }
    char body[513];
    int got = httpd_req_recv(req, body, len);
    if (got <= 0) {
        return httpd_resp_send_500(req);
    }
    body[got] = '\0';

    char ssid[33] = {0};
    char pass[65] = {0};
    if (!json_get_str(body, "ssid", ssid, sizeof(ssid)) || ssid[0] == '\0') {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Missing ssid");
    }
    json_get_str(body, "pass", pass, sizeof(pass));

    ds3_wifi_save_and_connect(ssid, pass);

    httpd_resp_set_type(req, "application/json");
    return httpd_resp_sendstr(req, "{\"ok\":true}");
}

static esp_err_t handle_ws(httpd_req_t *req)
{
    if (req->method == HTTP_GET) {
        // Disable Nagle's algorithm so 10-byte controller frames never stall 40-200 ms
        int fd = httpd_req_to_sockfd(req);
        if (fd >= 0) {
            int nodelay = 1;
            setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &nodelay, sizeof(nodelay));
            s_ws_fd = fd;
        }
        s_ws_clients++;
        ESP_LOGI(TAG, "WS client connected (fd=%d, count=%d, TCP_NODELAY=1)", fd, s_ws_clients);
        return ESP_OK;
    }

    httpd_ws_frame_t pkt = {0};
    esp_err_t ret = httpd_ws_recv_frame(req, &pkt, 0);
    if (ret != ESP_OK) {
        return ret;
    }
    if (pkt.type == HTTPD_WS_TYPE_CLOSE) {
        if (s_ws_clients > 0) s_ws_clients--;
        if (httpd_req_to_sockfd(req) == s_ws_fd) s_ws_fd = -1;
        ds3_usb_clear_web_input();
        return ESP_OK;
    }
    if (pkt.len == 0 || pkt.len > 64) {
        return ESP_OK;
    }

    uint8_t buf[64];
    pkt.payload = buf;
    ret = httpd_ws_recv_frame(req, &pkt, pkt.len);
    if (ret != ESP_OK) {
        return ret;
    }

    if (pkt.len >= 10 && buf[0] == 0x53) {
        ds3_input_state_t st = {
            .buttons   = (uint32_t)buf[1] | ((uint32_t)buf[2] << 8) | (((uint32_t)buf[3] & 0x01u) << 16),
            .lx        = buf[4],
            .ly        = buf[5],
            .rx        = buf[6],
            .ry        = buf[7],
            .l2_analog = buf[8],
            .r2_analog = buf[9],
            .accel_x   = DS3_IMU_NEUTRAL,
            .accel_y   = DS3_IMU_NEUTRAL,
            .accel_z   = DS3_IMU_Z_FLAT,
            .gyro_z    = DS3_IMU_NEUTRAL,
        };
        if (pkt.len >= 18) {
            st.accel_x = (uint16_t)(((uint16_t)buf[10] | ((uint16_t)buf[11] << 8)) & 0x03FFu);
            st.accel_y = (uint16_t)(((uint16_t)buf[12] | ((uint16_t)buf[13] << 8)) & 0x03FFu);
            st.accel_z = (uint16_t)(((uint16_t)buf[14] | ((uint16_t)buf[15] << 8)) & 0x03FFu);
            st.gyro_z  = (uint16_t)(((uint16_t)buf[16] | ((uint16_t)buf[17] << 8)) & 0x03FFu);
        }
        ds3_usb_set_web_input(&st);
    } else if (pkt.len >= 1 && buf[0] == 0x50) {
        ds3_host_status_t hs;
        ds3_usb_get_host_status(&hs);
        uint8_t resp[5] = {
            0x44,
            (uint8_t)((hs.usb_mounted && !hs.usb_suspended) ? 1 : 0),
            hs.player_leds,
            hs.rumble_large,
            hs.rumble_small,
        };
        httpd_ws_frame_t out = {
            .type = HTTPD_WS_TYPE_BINARY,
            .payload = resp,
            .len = sizeof(resp),
        };
        httpd_ws_send_frame(req, &out);
    }
    return ESP_OK;
}

static esp_err_t handle_404_captive(httpd_req_t *req, httpd_err_code_t err)
{
    (void)err;
    ds3_net_status_t ns;
    ds3_wifi_get_status(&ns);
    if (ns.state == DS3_WIFI_AP_SETUP) {
        httpd_resp_set_status(req, "302 Temporary Redirect");
        httpd_resp_set_hdr(req, "Location", "http://192.168.4.1/");
        return httpd_resp_send(req, "Redirecting to setup...", HTTPD_RESP_USE_STRLEN);
    }
    return httpd_resp_send_err(req, HTTPD_404_NOT_FOUND, "Not Found");
}

void ds3_web_init(void)
{
    httpd_config_t cfg = HTTPD_DEFAULT_CONFIG();
    cfg.stack_size = 8192;
    cfg.max_open_sockets = 7;
    cfg.lru_purge_enable = true;
    cfg.core_id = 0;         // Network plane (Core 0 with Wi-Fi + lwIP)
    cfg.task_priority = 8;   // Prioritize incoming controller packets over UI/idle

    if (httpd_start(&s_server, &cfg) != ESP_OK) {
        ESP_LOGE(TAG, "Failed to start HTTP server");
        return;
    }

    static const httpd_uri_t uri_root    = { .uri = "/",            .method = HTTP_GET,  .handler = handle_root };
    static const httpd_uri_t uri_wifi    = { .uri = "/wifi",        .method = HTTP_GET,  .handler = handle_wifi_page };
    static const httpd_uri_t uri_scan    = { .uri = "/api/scan",    .method = HTTP_GET,  .handler = handle_scan };
    static const httpd_uri_t uri_status  = { .uri = "/api/status",  .method = HTTP_GET,  .handler = handle_status };
    static const httpd_uri_t uri_mode    = { .uri = "/api/mode",    .method = HTTP_POST, .handler = handle_mode };
    static const httpd_uri_t uri_connect = { .uri = "/api/connect", .method = HTTP_POST, .handler = handle_connect };
    static const httpd_uri_t uri_ws      = { .uri = "/ws",          .method = HTTP_GET,  .handler = handle_ws, .is_websocket = true };

    httpd_register_uri_handler(s_server, &uri_root);
    httpd_register_uri_handler(s_server, &uri_wifi);
    httpd_register_uri_handler(s_server, &uri_scan);
    httpd_register_uri_handler(s_server, &uri_status);
    httpd_register_uri_handler(s_server, &uri_mode);
    httpd_register_uri_handler(s_server, &uri_connect);
    httpd_register_uri_handler(s_server, &uri_ws);
    httpd_register_err_handler(s_server, HTTPD_404_NOT_FOUND, handle_404_captive);

    ESP_LOGI(TAG, "HTTP + WebSocket server started on port 80");
}

int ds3_web_client_count(void)
{
    return s_ws_clients;
}

static void ws_push_status_work(void *arg)
{
    (void)arg;
    s_push_queued = false;
    int fd = s_ws_fd;
    if (!s_server || fd < 0) {
        return;
    }
    ds3_host_status_t hs;
    ds3_usb_get_host_status(&hs);
    uint8_t resp[5] = {
        0x44,
        (uint8_t)((hs.usb_mounted && !hs.usb_suspended) ? 1 : 0),
        hs.player_leds,
        hs.rumble_large,
        hs.rumble_small,
    };
    httpd_ws_frame_t out = {
        .type = HTTPD_WS_TYPE_BINARY,
        .payload = resp,
        .len = sizeof(resp),
    };
    if (httpd_ws_send_frame_async(s_server, fd, &out) != ESP_OK) {
        s_ws_fd = -1;
    }
}

bool ds3_web_notify_status(void)
{
    if (!s_server || s_ws_fd < 0) {
        return true; // No WS client connected; nothing to retry
    }
    if (s_push_queued) {
        return false; // Retry on next tick so latest state isn't lost
    }
    uint64_t now = (uint64_t)esp_timer_get_time();
    ds3_host_status_t hs;
    ds3_usb_get_host_status(&hs);
    bool is_stop = (hs.rumble_large == 0 && hs.rumble_small == 0);
    if (!is_stop && (now - s_last_push_us) < 16000ULL) {
        return false; // Rate-limited (~60 Hz); caller retries next tick
    }
    s_last_push_us = now;
    s_push_queued = true;
    if (httpd_queue_work(s_server, ws_push_status_work, NULL) != ESP_OK) {
        s_push_queued = false;
        return false;
    }
    return true;
}
