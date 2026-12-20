#pragma once

// Look of the WiFi setup pages, matched to the Ganamos app: Ganamos green,
// pill buttons, 13px corners, golden-ratio spacing (5/8/13/21/34 px), system
// font (the portal is offline, so no web fonts). Follows the phone's dark mode.
static const char PORTAL_CSS[] = R"CSS(
:root{--g:#16a34a;--fg:#0f172a;--mu:#64748b;--bd:#e2e8f0;--bg:#f8fafc;--card:#fff;--soft:#f1f5f9;--red:#ef4444}
@media(prefers-color-scheme:dark){:root{--g:#22c55e;--fg:#f8fafc;--mu:#94a3b8;--bd:#1e293b;--bg:#020817;--card:#0b1324;--soft:#1e293b}}
*{box-sizing:border-box}
body{margin:0;padding:21px 16px 34px;background:var(--bg);color:var(--fg);font:16px/1.5 -apple-system,BlinkMacSystemFont,'Segoe UI',Roboto,sans-serif;-webkit-text-size-adjust:100%}
.wrap{max-width:420px;margin:0 auto;padding:21px;background:var(--card);border:1px solid var(--bd);border-radius:21px;box-shadow:0 8px 34px rgba(15,23,42,.06)}
.head{display:flex;align-items:center;justify-content:space-between;gap:8px;margin:0 0 13px}
h1{margin:0;font-size:21px;line-height:1.3;font-weight:700;letter-spacing:-.01em;overflow-wrap:anywhere}
h2{margin:0;font-size:16px;line-height:1.4;font-weight:700}
.intro{margin:13px 0 21px;text-align:center}
.intro h1{font-size:26px;line-height:1.2;letter-spacing:-.02em}
.intro p{margin:8px 0 0;font-size:15px}
.pet{display:block;width:55px;height:55px;margin:0 auto 13px;filter:drop-shadow(0 0 10px rgba(139,92,246,.45))}
.icon{display:flex;align-items:center;justify-content:center;width:34px;height:34px;border-radius:50%;color:var(--mu);text-decoration:none}
.icon:active{background:var(--soft)}
.icon svg{width:20px;height:20px}
.back{display:inline-block;margin:0 0 8px;color:var(--mu);text-decoration:none;font-size:15px}
.net{display:flex;align-items:center;gap:8px;min-height:48px;margin:0 0 8px;padding:8px 16px;border:1px solid var(--bd);border-radius:13px;background:var(--card);color:var(--fg);font-weight:600;text-decoration:none}
.net:active{background:var(--soft)}
.net .n{flex:1;overflow-wrap:anywhere}
.net svg{width:14px;height:14px;color:var(--mu);flex:none}
.net .t{display:block;color:var(--mu);font-size:13px;font-weight:500}
.net.off{opacity:.6}
.bars{display:flex;align-items:flex-end;gap:2px;height:14px;flex:none}
.bars i{display:block;width:4px;border-radius:1px;background:var(--bd)}
.bars i:nth-child(1){height:5px}.bars i:nth-child(2){height:9px}.bars i:nth-child(3){height:14px}
.s1 i:nth-child(1),.s2 i:nth-child(-n+2),.s3 i{background:var(--mu)}
.muted{color:var(--mu);font-size:14px}
.again{display:flex;align-items:center;justify-content:center;gap:8px;height:44px;margin:13px 0 0;border:1px solid var(--bd);border-radius:999px;color:var(--fg);font-size:15px;font-weight:600;text-decoration:none}.again:active{background:var(--soft)}.again svg{width:16px;height:16px}.note{margin:13px 0 0;text-align:center}
.err{margin:0 0 13px;padding:13px 16px;border:1px solid var(--bd);border-left:4px solid var(--red);border-radius:13px;background:var(--soft);font-size:14px}
details{margin:13px 0 0;border-top:1px solid var(--bd);padding-top:13px}
summary{cursor:pointer;color:var(--mu);font-weight:600;list-style:none}
summary::-webkit-details-marker{display:none}
summary:before{content:'+ '}
details[open] summary:before{content:'\2212  '}
label{display:block;margin:13px 0 5px;font-size:14px;font-weight:600}
[data-l]::before{content:attr(data-l)}
.pw{-webkit-text-security:disc;text-security:disc}
input[type=text],input[type=password]{display:block;width:100%;height:48px;margin:0;padding:0 13px;border:1px solid var(--bd);border-radius:13px;background:var(--card);color:var(--fg);font:inherit;-webkit-appearance:none}
input:focus{outline:0;border-color:var(--g);box-shadow:0 0 0 3px rgba(22,163,74,.2)}
.show{display:flex;align-items:center;gap:8px;margin:13px 0 0;color:var(--mu);font-size:14px;font-weight:500}
.show input{width:20px;height:20px;margin:0;accent-color:var(--g)}
button{display:block;width:100%;height:48px;margin:21px 0 0;border:0;border-radius:999px;background:var(--g);color:#fff;font-family:inherit;font-size:16px;font-weight:600;line-height:48px}
.go{display:block;height:48px;margin:21px 0 0;border-radius:999px;background:var(--g);color:#fff;font-size:16px;font-weight:600;line-height:48px;text-align:center;text-decoration:none}
.ok{width:55px;height:55px;margin:0 auto 13px;border-radius:50%;background:var(--g);color:#fff;font-size:28px;font-weight:700;line-height:55px}
button:disabled{opacity:.4}
.center{text-align:center}
.spin{width:34px;height:34px;margin:13px auto 21px;border:3px solid rgba(100,116,139,.25);border-top-color:var(--g);border-radius:50%;animation:spin .9s linear infinite}
@keyframes spin{to{transform:rotate(360deg)}}
.net.busy{border-color:var(--g)}
.net.busy .bars,.net.busy svg{display:none}
.net.busy:after{content:'';width:16px;height:16px;flex:none;border:2px solid rgba(100,116,139,.3);border-top-color:var(--g);border-radius:50%;animation:spin .8s linear infinite}
.icon.busy svg{animation:spin .8s linear infinite}
body.wait .net:not(.busy){opacity:.5;pointer-events:none}
@media(prefers-reduced-motion:reduce){.spin{animation-duration:2.4s}}
)CSS";
