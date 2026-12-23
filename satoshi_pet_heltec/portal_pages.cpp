#include "portal_pages.h"
#include "portal_style.h"

std::string portalHtmlEscape(const std::string &s) {
  std::string out;
  out.reserve(s.size() + 8);
  for (char c : s) {
    switch (c) {
      case '&': out += "&amp;"; break;
      case '<': out += "&lt;"; break;
      case '>': out += "&gt;"; break;
      case '"': out += "&quot;"; break;
      case '\'': out += "&#39;"; break;
      default:
        // Control characters have no business in a network name
        if ((unsigned char)c < 0x20 || c == 0x7f) out += "&#65533;";
        else out += c;
    }
  }
  return out;
}

std::string portalUrlEncode(const std::string &s) {
  static const char *hex = "0123456789ABCDEF";
  std::string out;
  for (unsigned char c : s) {
    if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.' || c == '~') {
      out += (char)c;
    } else {
      out += '%';
      out += hex[c >> 4];
      out += hex[c & 15];
    }
  }
  return out;
}

// The lock is drawn once per page and reused on each network row (a page
// with 15 networks is about 2 KB smaller, so it reaches the phone sooner)
static const char *LOCK_DEF =
    "<svg width='0' height='0' style='position:absolute' aria-hidden='true'><symbol id='lk' viewBox='0 0 24 24'>"
    "<g fill='none' stroke='currentColor' stroke-width='2.5' stroke-linecap='round'>"
    "<rect x='5' y='11' width='14' height='10' rx='2'/><path d='M8 11V7a4 4 0 0 1 8 0v4'/></g></symbol></svg>";
static const char *LOCK_SVG = "<svg aria-label='Password'><use href='#lk'/></svg>";
static const char *REFRESH_SVG =
    "<svg viewBox='0 0 24 24' fill='none' stroke='currentColor' stroke-width='2' stroke-linecap='round' stroke-linejoin='round'>"
    "<path d='M21 12a9 9 0 1 1-3-6.7L21 8'/><path d='M21 3v5h-5'/></svg>";

// The satoshipet.com icon: purple-to-blue circle with the cat
static const char *PET_ICON_SVG =
    "<svg class='pet' viewBox='0 0 48 48' aria-hidden='true'><defs><linearGradient id='pg' x1='0' y1='0' x2='1' y2='1'>"
    "<stop offset='0' stop-color='#a78bfa'/><stop offset='1' stop-color='#3b82f6'/></linearGradient></defs>"
    "<circle cx='24' cy='24' r='24' fill='url(#pg)'/>"
    "<g transform='translate(12 12)' stroke='#fff' stroke-width='2' fill='none' stroke-linecap='round' stroke-linejoin='round'>"
    "<path d='M12 5c.67 0 1.35.09 2 .26 1.78-2 5.03-2.84 6.42-2.26 1.4.58-.42 7-.42 7 .57 1.07 1 2.24 1 3.44C21 17.9 16.97 21 12 21s-9-3.1-9-7.56c0-1.25.5-2.4 1-3.44 0 0-1.89-6.42-.5-7 1.39-.58 4.72.23 6.5 2.23A9.04 9.04 0 0 1 12 5Z'/>"
    "<path d='M8 14v.5M16 14v.5M11.25 16.25h1.5L12 17l-.75-.75Z'/></g></svg>";

static std::string head(const char *title, const char *extraHead = "") {
  std::string h =
      "<!DOCTYPE html><html lang='en'><head><meta charset='utf-8'>"
      "<meta name='viewport' content='width=device-width,initial-scale=1'>"
      "<title>";
  h += title;
  h += "</title><style>";
  h += PORTAL_CSS;
  h += "</style>";
  // Instant feedback: the pet's small web server can take a moment, so a tap
  // shows a spinner on the row (or "Joining..." on the button) right away.
  h += "<script>document.addEventListener('click',function(e){var a=e.target.closest&&e.target.closest('a.net,a.icon');"
       "if(a){a.classList.add('busy');document.body.classList.add('wait')}});"
       "document.addEventListener('submit',function(e){var b=e.target.querySelector('button');"
       "if(b){b.disabled=true;b.classList.add('busy');b.textContent='Joining...'}});"
       "window.addEventListener('pageshow',function(){document.body.classList.remove('wait');"
       "document.querySelectorAll('.busy').forEach(function(x){x.classList.remove('busy')})})</script>";
  h += extraHead;
  h += "</head><body><div class='wrap'>";
  return h;
}

static const char *FOOT = "</div></body></html>";

static int bars(int rssi) { return rssi >= -60 ? 3 : rssi >= -72 ? 2 : 1; }

std::string portalPageNetworks(const std::vector<PortalNet> &nets, bool scanning, const std::string &error) {
  // While scanning, reload every 2 s until the list is ready
  std::string p = head("Set up your pet", scanning ? "<meta http-equiv='refresh' content='2;url=/'>" : "");
  p += "<div class='intro'>";
  p += PET_ICON_SVG;
  p += "<h1>Set up your pet</h1>"
       "<p class='muted'>Connect your pet to your home Wi&#8209;Fi.</p></div>";
  p += "<div class='head'><h2>Choose your Wi&#8209;Fi</h2></div>";
  if (!error.empty()) p += "<div class='err' role='alert'>" + portalHtmlEscape(error) + "</div>";

  if (scanning) {
    p += "<div class='spin'></div><p class='muted center'>Looking for networks...</p>";
  } else if (nets.empty()) {
    p += "<p class='muted center'>No networks found yet.</p>";
  } else {
    p += LOCK_DEF;
    for (const PortalNet &n : nets) {
      // Work/school networks need a username too: listed (so nobody wonders
      // where theirs went) but not tappable
      if (n.enterprise) {
        p += "<div class='net off'><span class='n'>" + portalHtmlEscape(n.ssid) +
             "<span class='t'>Needs a work login. Won't work.</span></span></div>";
        continue;
      }
      p += "<a class='net' href='/join?s=" + portalUrlEncode(n.ssid) + (n.secure ? "" : "&amp;open=1") + "'>";
      p += "<span class='n'>" + portalHtmlEscape(n.ssid);
      if (bars(n.rssi) == 1) p += "<span class='t'>Weak here. Move the pet closer.</span>";
      p += "</span>";
      if (n.secure) p += LOCK_SVG;
      p += "<span class='bars s" + std::to_string(bars(n.rssi)) + "' aria-hidden='true'><i></i><i></i><i></i></span></a>";
    }
  }

  // Escape hatch for a network that isn't listed (just switched on, hidden,
  // out of range, or 5 GHz only): look again first, then type it in. The
  // pet's radio only hears 2.4 GHz, so everything listed above already
  // works; the band only needs explaining here. Open when nothing was found.
  p += nets.empty() && !scanning ? "<details open>" : "<details>";
  p += "<summary>Don't see your network?</summary>";
  if (!scanning) p += std::string("<a class='again' href='/scan'>") + REFRESH_SVG + "Search again</a>";
  p += "<p class='muted'>Your pet can only join 2.4&nbsp;GHz Wi&#8209;Fi, so 5&nbsp;GHz&#8209;only networks won't show up. "
       "Many routers have a 2.4&nbsp;GHz network too, sometimes with its own name. You can also type the name here.</p>"
       "<form method='POST' action='/connect' autocomplete='off'>"
       "<label for='os'>Network name</label>"
       "<input type='text' id='os' name='s' maxlength='32' autocapitalize='none' autocorrect='off' spellcheck='false'>"
       "<label for='op' data-l='Password'></label>"
       "<input type='text' id='op' name='p' maxlength='64' placeholder='Leave empty if none' autocomplete='one-time-code' autocapitalize='none' autocorrect='off' spellcheck='false'>"
       "<button id='ob' disabled>Join</button></form></details>"
       "<script>(function(){var s=document.getElementById('os'),p=document.getElementById('op'),b=document.getElementById('ob');"
       "function u(){b.disabled=!s.value||(p.value.length>0&&p.value.length<8)}s.oninput=p.oninput=u})()</script>";
  p += FOOT;
  return p;
}

// The password field is a plain text input, shown as typed (a Wi-Fi password
// is typed once, and seeing it avoids typos). A password field makes iOS
// treat this as a new account and offer a "strong password" instead of the
// keyboard: type=password does, and (newer iOS) so does a text input masked
// with CSS. "Hide password" masks it (class 'pw') after it has focus, which
// doesn't bring the offer up. iOS also offers one for a text input that it
// reads as a new account's password: "Password" next to it in the page text.
// So that word is drawn by CSS (data-l, not in the page text), and the field
// says it holds a one-time code, which iOS never offers a password for.
std::string portalPagePassword(const std::string &ssid, bool secure) {
  std::string name = portalHtmlEscape(ssid);
  std::string p = head("Set up your pet");
  p += "<a class='back' href='/'>&#8249; Networks</a>";
  p += "<div class='head'><h1>" + name + "</h1></div>";
  p += "<form method='POST' action='/connect' autocomplete='off'>";
  p += "<input type='hidden' name='s' value='" + name + "'>";
  if (secure) {
    p += "<label for='p' data-l='Password'></label>"
         "<input type='text' id='p' name='p' maxlength='64' autofocus autocomplete='one-time-code' autocapitalize='none' autocorrect='off' spellcheck='false' enterkeyhint='go' data-1p-ignore data-lpignore='true'>"
         "<label class='show'><input type='checkbox' id='sh'><span data-l='Hide password'></span></label>"
         "<button id='b' disabled>Join</button></form>"
         "<script>(function(){var p=document.getElementById('p'),b=document.getElementById('b');"
         "p.oninput=function(){b.disabled=p.value.length<8};"
         // Tapping the checkbox would move focus off the field and close the
         // keyboard, so the label toggles it by hand and the field keeps focus
         "var c=document.getElementById('sh'),l=c.parentNode;"
         "function t(){p.classList.toggle('pw',c.checked)}c.onchange=t;"
         "l.onmousedown=function(e){e.preventDefault()};"
         "l.ontouchend=function(e){e.preventDefault();c.checked=!c.checked;t();if(document.activeElement===p)p.focus()}})()</script>";
  } else {
    p += "<p class='muted'>This network has no password.</p><button>Join</button></form>";
  }
  p += FOOT;
  return p;
}

// While the pet joins, the page asks /status. Once it has joined, the page
// says what to do next. In the iPhone's Wi-Fi setup sheet no outside site can
// load (every name still points at the pet), so there it says to tap Done and
// open the Ganamos app; it reloads once so the sheet re-checks the network,
// which the pet now answers as online, and the sheet shows Done. In a normal
// browser it links to Ganamos, and goes there by itself once the pet's network
// is gone and the phone is back on home Wi-Fi.
std::string portalPageConnecting(const std::string &ssid, bool joined) {
  std::string name = portalHtmlEscape(ssid);
  std::string p = head("Connecting");
  p += std::string("<div class='center' id='w'") + (joined ? " hidden" : "") + "><div class='spin'></div>";
  p += "<h1>Connecting to " + name + "</h1>";
  p += "<p class='muted'>This takes a few seconds.</p></div>";
  p += std::string("<div class='center' id='k'") + (joined ? "" : " hidden") + "><div class='ok'>&#10003;</div>"
       "<h1>Your pet is online</h1>"
       "<p class='muted' id='m'>Tap Done, then scan your pet's screen again to finish.</p>"
       "<a class='go' id='g' style='display:none' href='" PORTAL_GANAMOS_URL "'>Open Ganamos</a></div>";
  // Each check gives up after 3 s: while the pet's radio is busy joining, a
  // request can stall, and without a timeout the page would stop checking
  p += std::string("<script>(function(){var ok=") + (joined ? "1" : "0") + ",miss=0;"
       // The iPhone setup sheet's browser leaves "Safari/" out of its name
       "var ua=navigator.userAgent,sheet=/iPhone|iPad|iPod/.test(ua)&&!/Safari\\//.test(ua);"
       "if(!sheet){document.getElementById('g').style.display='';"
       "document.getElementById('m').textContent='Now scan your pet\\'s screen again to finish, or open Ganamos and enter its code.'}"
       "function go(){location.href='" PORTAL_GANAMOS_URL "'}"
       "function tick(){var c=window.AbortController?new AbortController():null;"
       "var t=setTimeout(function(){if(c)c.abort()},3000);"
       "fetch('/status',{cache:'no-store',signal:c?c.signal:undefined}).then(function(r){clearTimeout(t);return r.json()}).then(function(j){miss=0;"
       "if(j.s==='ok'&&!ok){ok=1;if(sheet){location.replace('/');return}"
       "document.getElementById('w').hidden=true;document.getElementById('k').hidden=false}"
       "else if(j.s==='fail'){location.href='/';return}"
       "setTimeout(tick,1200)}).catch(function(){clearTimeout(t);"
       // the pet's network is gone: once it had joined, a browser heads to Ganamos
       "if(ok&&++miss>=2){if(!sheet)setTimeout(go,2500);return}setTimeout(tick,1500)})}"
       "setTimeout(tick,1500)})()</script>";
  p += FOOT;
  return p;
}

static int hexVal(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  return -1;
}

static std::string urlDecode(const std::string &s) {
  std::string out;
  for (size_t i = 0; i < s.size(); i++) {
    if (s[i] == '+') {
      out += ' ';
    } else if (s[i] == '%' && i + 2 < s.size() && hexVal(s[i + 1]) >= 0 && hexVal(s[i + 2]) >= 0) {
      out += (char)(hexVal(s[i + 1]) * 16 + hexVal(s[i + 2]));
      i += 2;
    } else {
      out += s[i];
    }
  }
  return out;
}

static bool findKey(const std::string &encoded, const char *key, std::string *value) {
  std::string k(key);
  size_t pos = 0;
  while (pos <= encoded.size()) {
    size_t end = encoded.find('&', pos);
    if (end == std::string::npos) end = encoded.size();
    std::string pair = encoded.substr(pos, end - pos);
    size_t eq = pair.find('=');
    if (urlDecode(pair.substr(0, eq)) == k) {
      if (value) *value = eq == std::string::npos ? "" : urlDecode(pair.substr(eq + 1));
      return true;
    }
    pos = end + 1;
  }
  return false;
}

std::string portalFormValue(const std::string &encoded, const char *key) {
  std::string v;
  findKey(encoded, key, &v);
  return v;
}

bool portalFormHas(const std::string &encoded, const char *key) { return findKey(encoded, key, nullptr); }
