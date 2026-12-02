#pragma once

// Look of the WiFi setup pages (WiFiManager), matched to the Ganamos app:
// Ganamos green, pill buttons, 13px corners, golden-ratio spacing
// (5/8/13/21/34 px), system font (the portal is offline, so no web fonts).
// WiFiManager adds this after its own stylesheet, so these rules win.
// Follows the phone's dark mode.
static const char PORTAL_HEAD[] PROGMEM = R"PORTAL(<style>
:root{--g:#16a34a;--fg:#0f172a;--mu:#64748b;--bd:#e2e8f0;--bg:#f8fafc;--card:#fff;--soft:#f1f5f9;--red:#ef4444}
@media(prefers-color-scheme:dark){:root{--g:#22c55e;--fg:#f8fafc;--mu:#94a3b8;--bd:#1e293b;--bg:#020817;--card:#0b1324;--soft:#1e293b}.q:after,.q:before{filter:invert(1)}}
body{margin:0;padding:21px 16px 34px;background:var(--bg);color:var(--fg);font:16px/1.5 -apple-system,BlinkMacSystemFont,'Segoe UI',Roboto,sans-serif;text-align:left;-webkit-text-size-adjust:100%}
.wrap{display:block;box-sizing:border-box;max-width:420px;min-width:0;margin:0 auto;padding:34px 21px 21px;background:var(--card);border:1px solid var(--bd);border-radius:21px;box-shadow:0 8px 34px rgba(15,23,42,.06)}
br{display:none}.msg br{display:inline}
h1{margin:0 0 8px;font-size:26px;line-height:1.2;font-weight:700;letter-spacing:-.02em;text-align:center;color:var(--fg)}
h1:before{content:'';display:block;width:55px;height:55px;margin:0 auto 13px;border-radius:50%;background:var(--g) url("data:image/svg+xml,%3Csvg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 24 24' fill='none' stroke='white' stroke-width='2' stroke-linecap='round' stroke-linejoin='round'%3E%3Cpath d='M12 5c.67 0 1.35.09 2 .26 1.78-2 5.03-2.84 6.42-2.26 1.4.58-.42 7-.42 7 .57 1.07 1 2.24 1 3.44C21 17.9 16.97 21 12 21s-9-3.1-9-7.56c0-1.25.5-2.4 1-3.44 0 0-1.89-6.42-.5-7 1.39-.58 4.72.23 6.5 2.23A9.04 9.04 0 0 1 12 5Z'/%3E%3Cpath d='M8 14v.5M16 14v.5M11.25 16.25h1.5L12 17l-.75-.75Z'/%3E%3C/svg%3E") center/30px no-repeat}
h1+h3{display:none}
h3{margin:21px 0 8px;font-size:13px;font-weight:600;letter-spacing:.08em;text-transform:uppercase;color:var(--mu)}
.lead{margin:0 0 21px;padding:0;text-align:center;color:var(--mu);font-size:15px}
.wrap:has(form[action=wifisave]):before,.wrap:has(dl):before,.wrap:has(>.msg:first-child):before{display:block;margin:0 0 13px;font-size:21px;font-weight:700;letter-spacing:-.01em}
.wrap:has(form[action=wifisave]):before{content:'Choose your Wi\2011 Fi'}
.wrap:has(dl):before{content:'Device info'}
.wrap:has(>.msg:first-child):before{content:'Connecting your pet\2026'}
form{margin:0 0 8px}
button,input[type=submit]{display:block;width:100%;height:48px;margin:0;padding:0 21px;border:0;border-radius:999px;background:var(--g);color:#fff;font-family:inherit;font-size:16px;font-weight:600;line-height:48px;letter-spacing:.01em;transition:opacity .15s}
button:active{opacity:.7!important;transition-delay:0s}
form[action='/info'] button,button[name=refresh]{background:var(--soft);color:var(--fg)}
form[action=wifisave] button{margin-top:21px}
label{display:block;margin:13px 0 5px;font-size:14px;font-weight:600}
input:not([type=checkbox]){display:block;box-sizing:border-box;width:100%;height:48px;margin:0;padding:0 13px;border:1px solid var(--bd);border-radius:13px;background:var(--card);color:var(--fg);font-family:inherit;font-size:16px;-webkit-appearance:none}
input:not([type=checkbox]):focus{outline:0;border-color:var(--g);box-shadow:0 0 0 3px rgba(22,163,74,.2)}
input::placeholder{color:var(--mu);opacity:.7}
#p{margin-bottom:13px}
input[type=checkbox]{width:20px;height:20px;margin:0 8px 0 0;vertical-align:middle;accent-color:var(--g)}
label[for=showpass]{display:inline;margin:0;font-weight:500;line-height:20px;vertical-align:middle;color:var(--mu)}
.wrap>div:not(.msg){display:flex;align-items:center;box-sizing:border-box;margin:0 0 8px;padding:13px 16px;border:1px solid var(--bd);border-radius:13px;background:var(--card)}
.wrap>div:not(.msg) a{flex:1;color:var(--fg);font-weight:600;text-decoration:none}
.q{float:none;opacity:.55}
.msg{box-sizing:border-box;margin:21px 0 0;padding:13px 16px;border:1px solid var(--bd);border-left:4px solid var(--mu);border-radius:13px;background:var(--soft);color:var(--fg);font-size:14px}
.msg.S{border-left-color:var(--g)}.msg.D{border-left-color:var(--red)}
/* Saved page: WiFiManager's fixed text is swapped for plainer words and a spinner */
.wrap>.msg:first-child{padding:34px 21px 26px;border:1px solid var(--bd);text-align:center;font-size:0}
.wrap>.msg:first-child br{display:none}
.wrap>.msg:first-child:before{content:'';display:block;width:34px;height:34px;margin:0 auto 21px;border:3px solid rgba(100,116,139,.25);border-top-color:var(--g);border-radius:50%;animation:spin .9s linear infinite}
.wrap>.msg:first-child:after{content:'Your pet is joining your Wi\2011 Fi. Your phone will leave this network now, so watch the pet\2019 s screen. If it can\2019 t connect, SatoshiPet\2011 Setup comes back so you can try again.';font-size:15px;line-height:1.5}
@keyframes spin{to{transform:rotate(360deg)}}
@media(prefers-reduced-motion:reduce){.wrap>.msg:first-child:before{animation-duration:2.4s}}
hr{margin:8px 0 13px;border:0;border-top:1px solid var(--bd)}
dl{margin:0}dt{font-size:13px;font-weight:500;color:var(--mu)}dd{margin:0 0 13px;padding:0;font-weight:600;word-break:break-all}
progress{width:100%;accent-color:var(--g)}
a{color:var(--g)}
</style>)PORTAL";

// Shown above the root menu (the "custom" menu item).
static const char PORTAL_INTRO[] PROGMEM =
  "<p class='lead'>Connect your pet to your home Wi&#8209;Fi so it can earn sats. "
  "It works with 2.4&nbsp;GHz networks only.</p>";
