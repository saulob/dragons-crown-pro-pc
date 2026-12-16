// The private dashboard (/admin): a static shell, its stylesheet and script, served same-origin under a strict CSP.
// The script keeps the token in memory, in this tab's sessionStorage only when asked, and sends it as a Bearer header.
export const ADMIN_HTML = String.raw`<!doctype html>
<html lang="en">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<meta name="referrer" content="no-referrer">
<meta name="robots" content="noindex, nofollow">
<title>DCP Online Admin</title>
<link rel="stylesheet" href="/admin/app.css">
</head>
<body>
<header class="top">
  <div class="top-bar">
    <h1>Dragon's Crown Pro PC · Online Admin</h1>
    <div id="session" class="session" hidden>
      <button id="menu-button" type="button" class="icon-button" aria-label="Dashboard session menu" aria-haspopup="true" aria-expanded="false" aria-controls="session-menu"><span class="bars" aria-hidden="true"></span></button>
      <div id="session-menu" class="menu" role="menu" aria-label="Dashboard session" hidden>
        <p class="menu-title">Dashboard session</p>
        <p id="session-state" class="muted"></p>
        <button id="signout" type="button" role="menuitem" class="quiet">Sign out</button>
      </div>
    </div>
  </div>
  <p class="muted">Dashboard: anonymous aggregate statistics of the online service, days in America/Sao_Paulo. Bugs: reports players sent from the launcher.</p>
</header>
<main>
  <form id="login" class="panel login" autocomplete="off">
    <label for="token">Dashboard token</label>
    <input id="token" type="password" autocomplete="off" spellcheck="false" required>
    <label class="check"><input id="remember" type="checkbox"> Keep for this tab</label>
    <button type="submit">Open dashboard</button>
    <p id="login-error" class="error" role="alert"></p>
  </form>
  <section id="dash" hidden>
    <nav class="tabs" role="tablist" aria-label="Admin sections">
      <button id="tab-dashboard" type="button" role="tab" aria-selected="true" aria-controls="view-dashboard">Dashboard</button>
      <button id="tab-bugs" type="button" role="tab" aria-selected="false" aria-controls="view-bugs">Bugs <span id="bug-new-count" class="tab-count" title="Reports with status New">–</span></button>
    </nav>
    <div id="view-dashboard" role="tabpanel" aria-labelledby="tab-dashboard">
    <div class="toolbar">
      <label for="range">Range</label>
      <select id="range">
        <option value="7">7 days</option>
        <option value="30" selected>30 days</option>
        <option value="90">90 days</option>
        <option value="365">365 days</option>
      </select>
      <button id="refresh" type="button">Refresh</button>
      <span id="status" class="muted" role="status"></span>
    </div>
    <div class="cards">
      <div class="card" tabindex="0" data-help="Players connected to the online service right now, counted once per connected account"><span class="label">Online now</span><span id="c-online" class="value">–</span></div>
      <div class="card" tabindex="0" data-help="Players currently occupying a seat in an online room"><span class="label">In rooms</span><span id="c-in-rooms" class="value">–</span></div>
      <div class="card" tabindex="0" data-help="Multiplayer rooms currently open"><span class="label">Open rooms</span><span id="c-rooms" class="value">–</span></div>
      <div class="card" tabindex="0" data-help="Highest number of players online at the same time today"><span class="label">Peak today</span><span id="c-peak" class="value">–</span></div>
      <div class="card" tabindex="0" data-help="Online sessions started today, with reconnects inside the existing 10-minute deduplication window not counted again"><span class="label">Sessions today</span><span id="c-sessions" class="value">–</span></div>
      <div class="card" tabindex="0" data-help="Multiplayer rooms created today"><span class="label">Rooms today</span><span id="c-rooms-today" class="value">–</span></div>
      <div class="card" tabindex="0" data-help="Successful room joins today, not unique players, and the same player can contribute more than one join"><span class="label">Joins today</span><span id="c-joins-today" class="value">–</span></div>
    </div>
    <h2 class="section">Period comparison</h2>
    <div class="panel">
      <p id="compare-note" class="muted"></p>
      <div class="scroll"><table id="compare"></table></div>
    </div>
    <h2 class="section">Multiplayer activity</h2>
    <div class="panel">
      <p id="activity-note" class="muted"></p>
      <div class="cards" id="activity"></div>
      <div class="grid">
        <div id="d-occupancy"></div>
        <div id="d-lifetime"></div>
      </div>
      <h2>Platforms in multiplayer rooms</h2>
      <p id="platform-note" class="muted"></p>
      <div class="cards" id="platform-cards"></div>
      <div class="scroll"><table id="d-mix"></table></div>
      <h2 class="sub">Difficulty in multiplayer rooms</h2>
      <p id="difficulty-note" class="muted"></p>
      <p id="difficulty-unknown" class="muted"></p>
      <div id="d-difficulty"></div>
    </div>
    <h2 class="section">Comms Wheel Usage</h2>
    <div class="panel">
      <p id="comms-note" class="muted"></p>
      <div class="cards" id="comms-totals"></div>
      <div class="scroll"><table id="comms-table"></table></div>
    </div>
    <h2 class="section">Characters &amp; parties</h2>
    <div class="panel">
      <p class="muted">Anonymous aggregate party snapshots from compatible clients: the classes in an online party, never who played them. Game versions that do not report parties are not counted here, so a range without data means nothing was reported, not that nobody played.</p>
      <p id="party-note" class="muted"></p>
      <div class="cards" id="party-cards"></div>
      <div class="grid">
        <div id="d-character"></div>
        <div id="d-host"></div>
        <div id="d-party-size"></div>
      </div>
      <div id="d-composition"></div>
    </div>
    <h2 class="section">Early Story Online</h2>
    <div class="panel">
      <p id="story-note" class="muted"></p>
      <div class="cards" id="story-live"></div>
      <div class="cards" id="story-totals"></div>
      <h2>Early Story Online Users</h2>
      <p id="story-users-note" class="muted"></p>
      <div class="scroll"><table id="story-users"></table></div>
    </div>
    <h2 class="section">Boss Battle Online</h2>
    <div class="panel">
      <p id="boss-note" class="muted"></p>
      <div class="cards" id="boss-live"></div>
      <div class="cards" id="boss-totals"></div>
      <h2>Top Bosses</h2>
      <p id="boss-top-note" class="muted"></p>
      <div class="scroll"><table id="boss-top"></table></div>
    </div>
    <h2 class="section">Boss Battle Results</h2>
    <div class="panel">
      <div class="toolbar">
        <label for="bt-period">Period</label>
        <select id="bt-period">
          <option value="day">Last 24 Hours</option>
          <option value="week">Last 7 Days</option>
          <option value="month" selected>Last 30 Days</option>
          <option value="all">All Time</option>
        </select>
      </div>
      <p id="bt-note" class="muted"></p>
      <div class="cards" id="bt-cards"></div>
      <h2>Most Played Bosses</h2>
      <div class="scroll"><table id="bt-played"></table></div>
      <h2>Most Defeated Bosses</h2>
      <div class="scroll"><table id="bt-defeated"></table></div>
      <h2>Hardest Bosses</h2>
      <p id="bt-hardest-note" class="muted"></p>
      <div class="scroll"><table id="bt-hardest"></table></div>
      <h2>Most Played Classes</h2>
      <div class="scroll"><table id="bt-classes"></table></div>
      <h2>Play Modes</h2>
      <div class="scroll"><table id="bt-modes"></table></div>
      <h2>Fight All</h2>
      <div class="scroll"><table id="bt-fight-all"></table></div>
      <h2>Integrity</h2>
      <div class="scroll"><table id="bt-integrity"></table></div>
      <h2>Telemetry Health</h2>
      <p id="bt-health-note" class="muted"></p>
      <div class="cards" id="bt-health"></div>
      <div class="scroll"><table id="bt-health-detail"></table></div>
    </div>
    <h2 class="section">Trophies</h2>
    <div class="panel">
      <p id="tr-note" class="muted"></p>
      <div class="cards" id="tr-cards"></div>
      <h2>Top 10 Most Earned Trophies</h2>
      <div class="scroll"><table id="tr-top"></table></div>
      <h2>Leaderboards Errors</h2>
      <div class="scroll"><table id="lb-errors"></table></div>
    </div>
    <h2 class="section">Combat Statistics</h2>
    <div class="panel">
      <p id="cb-note" class="muted"></p>
      <div class="cards" id="cb-cards"></div>
      <h2>By Class</h2>
      <div class="scroll"><table id="cb-classes"></table></div>
      <h2>Combat Batches</h2>
      <p id="cb-batches-note" class="muted"></p>
      <div class="cards" id="cb-batches"></div>
      <div class="scroll"><table id="cb-reasons"></table></div>
    </div>
    <h2 class="section">Online Integrity</h2>
    <div class="panel">
      <p id="integrity-note" class="muted"></p>
      <div class="cards" id="integrity-live"></div>
      <div id="d-integrity"></div>
    </div>
    <h2 class="section">Android Devices</h2>
    <div class="panel">
      <div class="toolbar fields">
        <div class="field"><label for="ad-days">Period</label>
          <select id="ad-days">
            <option value="1">Last 24 Hours</option>
            <option value="7">Last 7 Days</option>
            <option value="30" selected>Last 30 Days</option>
            <option value="90">Last 90 Days</option>
          </select></div>
        <div class="field"><label for="ad-version">App version</label><select id="ad-version"><option value="">All</option></select></div>
        <div class="field"><label for="ad-android">Android</label><select id="ad-android"><option value="">All</option></select></div>
        <div class="field"><label for="ad-gpu">GPU</label><select id="ad-gpu"><option value="">All</option></select></div>
        <div class="field"><label for="ad-driver">Driver</label><select id="ad-driver"><option value="">All</option></select></div>
        <div class="field"><label for="ad-model">Device</label><select id="ad-model"><option value="">All</option></select></div>
      </div>
      <p id="ad-note" class="muted"></p>
      <div class="cards metrics" id="ad-cards"></div>
      <h2>Session Outcomes</h2>
      <div class="scroll"><table id="ad-outcomes"></table></div>
      <h2>By Device</h2>
      <p id="ad-sample-note" class="muted"></p>
      <div class="scroll"><table id="ad-models"></table></div>
      <h2>By GPU</h2>
      <div class="scroll"><table id="ad-gpus"></table></div>
      <h2>By Graphics Driver</h2>
      <div class="scroll"><table id="ad-drivers"></table></div>
      <h2>Devices and Software</h2>
      <div class="grid">
        <div id="ad-d-model"></div>
        <div id="ad-d-manufacturer"></div>
        <div id="ad-d-android"></div>
        <div id="ad-d-api"></div>
        <div id="ad-d-soc"></div>
        <div id="ad-d-gpu"></div>
        <div id="ad-d-vulkan-device"></div>
        <div id="ad-d-driver"></div>
        <div id="ad-d-turnip"></div>
        <div id="ad-d-vulkan"></div>
        <div id="ad-d-ram"></div>
        <div id="ad-d-duration"></div>
        <div id="ad-d-crash"></div>
        <div id="ad-d-mode"></div>
      </div>
      <h2>Delivery Health</h2>
      <p id="ad-health-note" class="muted"></p>
      <div class="cards" id="ad-health"></div>
    </div>
    <h2 class="section">Historical activity</h2>
    <div class="panel">
      <h2>Usage over time</h2>
      <p class="muted">Highest value in each 15-minute interval; kept for 90 days.</p>
      <div id="usage" class="chart"></div>
    </div>
    <div>
      <div class="panel"><h2>Sessions by day</h2><div id="h-sessions" class="chart"></div></div>
      <div class="panel"><h2>Rooms created by day</h2><div id="h-rooms" class="chart"></div></div>
      <div class="panel"><h2>Successful joins by day</h2><div id="h-joins" class="chart"></div></div>
      <div class="panel"><h2>Peak online by day</h2><div id="h-peak-online" class="chart"></div></div>
      <div class="panel"><h2>Peak in rooms by day</h2><div id="h-peak-rooms" class="chart"></div></div>
    </div>
    <div class="panel">
      <h2>Daily totals</h2>
      <div class="scroll"><table id="daily"></table></div>
    </div>
    <h2 class="section">Connection health</h2>
    <div class="panel">
      <p class="muted">Operational counts for the selected range. They describe the service, not players.</p>
      <div class="cards" id="health"></div>
    </div>
    <details class="panel">
      <summary>Incompatibility rejects by reason</summary>
      <div id="rejects"></div>
    </details>
    <h2 class="section">Platforms and countries</h2>
    <div class="grid">
      <div class="panel"><h2>Platform</h2><div id="d-platform"></div></div>
      <div class="panel"><h2>Port version</h2><div id="d-version"></div></div>
      <div class="panel"><h2>Country</h2><div id="d-country"></div></div>
    </div>
    <details class="panel">
      <summary>Connected clients as reported</summary>
      <p id="d-clients-note" class="empty">Waiting for the first summary.</p>
      <div class="scroll"><table id="d-clients"></table></div>
    </details>
    <h2 class="section">Shared Online</h2>
    <div class="panel">
      <p id="so-note" class="muted">Waiting for the first summary.</p>
      <div class="cards" id="so-cards"></div>
      <div class="scroll"><table id="so-projects"></table></div>
    </div>
    <div class="grid">
      <div class="panel"><h2>Rooms now by composition</h2><div class="scroll"><table id="so-classes"></table></div></div>
      <div class="panel"><h2>Rooms now by host client</h2><div class="scroll"><table id="so-hosts"></table></div></div>
    </div>
    <details class="panel">
      <summary>Active rooms</summary>
      <p class="muted">Newest first, at most 50. No room code, name, account or address is sent to this page.</p>
      <div class="scroll"><table id="so-active"></table></div>
    </details>
    <details class="panel">
      <summary>Shared Online history</summary>
      <p id="so-history-note" class="muted"></p>
      <div class="scroll"><table id="so-h-projects"></table></div>
      <div class="scroll"><table id="so-h-daily"></table></div>
      <div class="grid">
        <div class="panel"><h2>Rooms with a guest by clients</h2><div class="scroll"><table id="so-h-rooms"></table></div></div>
        <div class="panel"><h2>Joins by host and joining client</h2><div class="scroll"><table id="so-h-joins"></table></div></div>
        <div class="panel"><h2>Mixed room duration</h2><div class="scroll"><table id="so-h-lifetime"></table></div></div>
        <div class="panel"><h2>Party reports by room composition</h2><div class="scroll"><table id="so-h-party"></table></div></div>
      </div>
      <div class="scroll"><table id="so-h-mix"></table></div>
      <div class="scroll"><table id="so-h-versions"></table></div>
    </details>
    <h2 class="section">Abuse protection</h2>
    <details class="panel">
      <summary>Protection counters</summary>
      <div id="abuse"></div>
    </details>
    <div class="panel notes">
      <h2>How to read this</h2>
      <ul>
        <li>A session is one connection of a launcher or game that went online. The launcher and the game each count,
          and a reconnect within ten minutes of a counted session does not count again. Sessions are not players: there is no unique-player count, except for Early Story Online, which lists its users.</li>
        <li>Platform, version and country by day count sessions started. "Now" counts players online, one per account,
          from the connections open at this moment.</li>
        <li>Country comes from Cloudflare and is stored only as a daily count. Unknown: Cloudflare did not say.</li>
        <li>A room is counted when its last seat is gone. Its party size is the most seats it held at once; a room with a
          party of 1 never had a guest. Lifetime runs from creation to that moment and includes the 30-second seat grace.
          Rooms open when the Worker was updated are not counted.</li>
        <li>Joins are successful room joins. They are not unique players: a player entering several rooms counts once per room.</li>
        <li>Relay rooms are rooms in which the relay forwarded at least one frame. The lobby cannot see peer-to-peer
          traffic, so the share of rooms that connected directly is not measured.</li>
        <li>Period comparison sets the selected range (including today so far) against the same number of days before it.
          No percentage is shown when the earlier period has nothing to compare with.</li>
        <li>The statistics store no names, Friend Codes, accounts, addresses, rooms or gameplay. Bug Reports hold what a
          player chose to send, and a report is removed once the newest 500 no longer include it.</li>
      </ul>
    </div>
    </div>
    <div id="view-bugs" role="tabpanel" aria-labelledby="tab-bugs" hidden>
      <div class="panel">
        <p class="muted">Reports players sent from the launcher, newest first. The log of a report is stored as the player previewed it and is shown and downloaded exactly as stored. No account or address is kept with a report, and the newest 500 are kept.</p>
        <div class="toolbar">
          <label for="bug-version">Launcher version</label>
          <select id="bug-version"></select>
          <label for="bug-build">Game build</label>
          <select id="bug-build"></select>
          <label for="bug-day">Date</label>
          <input id="bug-day" type="date">
          <label for="bug-status-filter">Status</label>
          <select id="bug-status-filter">
            <option value="">All statuses</option>
            <option value="new">New</option>
            <option value="investigating">Investigating</option>
            <option value="awaiting_player_test">Awaiting player test</option>
            <option value="fixed">Fixed</option>
            <option value="cannot_reproduce">Cannot reproduce</option>
            <option value="duplicate">Duplicate</option>
            <option value="not_a_bug">Not a bug</option>
            <option value="closed">Closed</option>
          </select>
          <label for="bug-feedback-filter">Player feedback</label>
          <select id="bug-feedback-filter">
            <option value="">All</option>
            <option value="pending">Awaiting response</option>
            <option value="fixed">Confirmed fixed</option>
            <option value="not_fixed">Still happening</option>
          </select>
          <button id="bug-refresh" type="button">Refresh</button>
          <span id="bug-count" class="muted" role="status"></span>
        </div>
        <div class="scroll bug-list"><table id="bug-list"></table></div>
      </div>
      <div id="bug-detail" class="panel bug-detail" hidden>
        <div class="toolbar bug-header">
          <h2 id="bug-title"></h2>
          <button id="bug-download" type="button">Download log</button>
          <button id="bug-download-dump" type="button" hidden>Download minidump</button>
          <button id="bug-copy" type="button" class="quiet">Copy log</button>
          <span id="bug-note" class="muted" role="status"></span>
          <button id="bug-close" type="button" class="quiet bug-close">Close report</button>
        </div>
        <p id="bug-text" class="bug-text"></p>
        <dl id="bug-facts" class="bug-facts"></dl>
        <h3>Report status</h3>
        <div class="bug-status-form">
          <label for="bug-status">Status</label>
          <select id="bug-status">
            <option value="new">New</option>
            <option value="investigating">Investigating</option>
            <option value="awaiting_player_test">Awaiting player test</option>
            <option value="fixed">Fixed</option>
            <option value="cannot_reproduce">Cannot reproduce</option>
            <option value="duplicate">Duplicate</option>
            <option value="not_a_bug">Not a bug</option>
            <option value="closed">Closed</option>
          </select>
          <p id="bug-status-meaning" class="muted"></p>
          <div id="bug-feedback" class="bug-feedback" hidden>
            <h3>Player feedback</h3>
            <p id="bug-feedback-state" class="bug-feedback-state"></p>
            <dl id="bug-feedback-facts" class="bug-facts"></dl>
          </div>
          <div id="bug-fixed-field" class="bug-status-field" hidden>
            <label for="bug-fixed">Fixed in version</label>
            <input id="bug-fixed" type="text" maxlength="32" autocomplete="off" placeholder="0.9.3">
          </div>
          <div class="bug-status-field">
            <label for="bug-message">Message to player</label>
            <textarea id="bug-message" rows="3" maxlength="500"></textarea>
          </div>
          <div class="toolbar">
            <button id="bug-status-save" type="button">Save status</button>
            <span id="bug-status-note" class="muted" role="status"></span>
          </div>
        </div>
        <h3 id="bug-log-name"></h3>
        <p class="muted bug-snapshot">This is the sanitized log snapshot captured when the report was sent. Previous report IDs may appear if they were already present in the selected log.</p>
        <pre id="bug-log" class="bug-log" tabindex="0"></pre>
        <div class="bug-danger">
          <h3>Delete report</h3>
          <p class="muted">Permanently removes this report, its log and the status its player sees. Meant for test and unwanted reports.</p>
          <button id="bug-delete" type="button" class="danger">Delete report</button>
        </div>
      </div>
    </div>
  </section>
</main>
<div id="delete-backdrop" class="backdrop" hidden>
  <div id="delete-dialog" class="dialog" role="alertdialog" aria-modal="true" aria-labelledby="delete-title" aria-describedby="delete-text">
    <h2 id="delete-title"></h2>
    <p id="delete-text">This removes the stored report and log and cannot be undone.</p>
    <p id="delete-error" class="error" role="alert"></p>
    <div class="dialog-actions">
      <button id="delete-cancel" type="button" class="quiet">Cancel</button>
      <button id="delete-confirm" type="button" class="danger">Delete report</button>
    </div>
  </div>
</div>
<div id="tip" class="tip" hidden></div>
<script src="/admin/app.js"></script>
</body>
</html>
`;

export const ADMIN_CSS = String.raw`:root {
  color-scheme: light;
  --surface-0: #f3f3f1;
  --surface-1: #fcfcfb;
  --border: #dcdbd6;
  --grid: #e7e6e2;
  --text-primary: #0b0b0b;
  --text-secondary: #52514e;
  --text-muted: #6d6c67;
  --accent: #2a78d6;
  --series-1: #2a78d6;
  --series-2: #eb6834;
  --series-3: #1baf7a;
  --error: #b42318;
}
@media (prefers-color-scheme: dark) {
  :root:where(:not([data-theme="light"])) {
    color-scheme: dark;
    --surface-0: #111110;
    --surface-1: #1a1a19;
    --border: #34332f;
    --grid: #2a2a27;
    --text-primary: #f0efec;
    --text-secondary: #c3c2b7;
    --text-muted: #9a998f;
    --accent: #3987e5;
    --series-1: #3987e5;
    --series-2: #d95926;
    --series-3: #199e70;
    --error: #f97066;
  }
}
:root[data-theme="dark"] {
  color-scheme: dark;
  --surface-0: #111110;
  --surface-1: #1a1a19;
  --border: #34332f;
  --grid: #2a2a27;
  --text-primary: #f0efec;
  --text-secondary: #c3c2b7;
  --text-muted: #9a998f;
  --accent: #3987e5;
  --series-1: #3987e5;
  --series-2: #d95926;
  --series-3: #199e70;
  --error: #f97066;
}
* { box-sizing: border-box; }
[hidden] { display: none !important; }
html { -webkit-text-size-adjust: 100%; }
body {
  margin: 0;
  background: var(--surface-0);
  color: var(--text-primary);
  font: 15px/1.45 system-ui, -apple-system, "Segoe UI", Roboto, sans-serif;
}
.top, main { max-width: 1120px; margin: 0 auto; padding: 0 16px; }
.top { padding-top: 24px; }
.top-bar { display: flex; align-items: flex-start; justify-content: space-between; gap: 12px; }
h1 { font-size: 22px; margin: 0 0 4px; min-width: 0; }
.session { position: relative; flex: none; }
.icon-button { padding: 8px 10px; background: transparent; color: var(--text-secondary); border-color: var(--border); line-height: 0; }
.icon-button[aria-expanded="true"] { color: var(--text-primary); border-color: var(--accent); }
.bars, .bars::before, .bars::after { display: block; width: 18px; height: 2px; border-radius: 1px; background: currentColor; }
.bars { position: relative; }
.bars::before, .bars::after { content: ""; position: absolute; left: 0; }
.bars::before { top: -6px; }
.bars::after { top: 6px; }
.menu { position: absolute; right: 0; top: calc(100% + 6px); z-index: 20; width: 260px; padding: 12px; background: var(--surface-1); border: 1px solid var(--border); border-radius: 10px; box-shadow: 0 6px 20px rgba(0, 0, 0, .18); }
.menu-title { margin: 0 0 4px; font-weight: 600; }
.menu .muted { margin: 0 0 12px; }
.menu button { width: 100%; }
h2 { font-size: 15px; margin: 0 0 8px; }
h2.section { font-size: 17px; margin: 24px 0 10px; }
h2.sub { margin-top: 24px; }
.up { color: var(--series-3); }
.down { color: var(--error); }
.muted { color: var(--text-muted); margin: 0 0 12px; font-size: 13px; }
.panel {
  background: var(--surface-1);
  border: 1px solid var(--border);
  border-radius: 10px;
  padding: 16px;
  margin: 0 0 16px;
  min-width: 0;
}
.login { max-width: 420px; display: grid; gap: 10px; }
.check { display: flex; gap: 8px; align-items: center; color: var(--text-secondary); }
input[type="password"], input[type="date"], select {
  font: inherit;
  padding: 8px 10px;
  border: 1px solid var(--border);
  border-radius: 6px;
  background: var(--surface-0);
  color: var(--text-primary);
  width: 100%;
}
select, input[type="date"] { width: auto; }
button {
  font: inherit;
  padding: 8px 14px;
  border-radius: 6px;
  border: 1px solid var(--accent);
  background: var(--accent);
  color: #fff;
  cursor: pointer;
}
button.quiet { background: transparent; color: var(--text-secondary); border-color: var(--border); }
.error { color: var(--error); margin: 0; min-height: 1.2em; }
.toolbar { display: flex; flex-wrap: wrap; gap: 10px; align-items: center; margin: 0 0 16px; }
.toolbar #status { flex: 1; margin: 0; }
.cards { display: grid; grid-template-columns: repeat(auto-fit, minmax(150px, 1fr)); gap: 12px; margin: 0 0 8px; }
.card {
  background: var(--surface-1);
  border: 1px solid var(--border);
  border-radius: 10px;
  padding: 14px 16px;
  display: flex;
  flex-direction: column;
}
.card[data-help] { cursor: help; }
.card[data-help]:focus-visible { outline: 2px solid var(--accent); outline-offset: 2px; }
.card .label { color: var(--text-secondary); font-size: 13px; }
.card .value { font-size: 30px; font-weight: 600; font-variant-numeric: tabular-nums; }
.card .detail { color: var(--text-muted); font-size: 12px; }
.cards.metrics { grid-template-columns: repeat(auto-fit, minmax(min(100%, 180px), 1fr)); grid-auto-rows: 1fr; }
.cards.metrics .value { font-size: clamp(22px, 2.4vw, 28px); white-space: nowrap; }
.toolbar.fields { align-items: flex-end; }
.field { display: flex; flex-direction: column; gap: 4px; min-width: 0; }
.field label { font-size: 12px; font-weight: 600; color: var(--text-secondary); }
.field select { min-width: 8.5em; max-width: 100%; }
.grid { display: grid; grid-template-columns: repeat(auto-fit, minmax(280px, 1fr)); gap: 16px; }
.grid .panel { margin: 0 0 16px; }
.chart svg { display: block; width: 100%; height: auto; }
.chart .axis { fill: var(--text-muted); font-size: 11px; }
.chart .gridline { stroke: var(--grid); stroke-width: 1; }
.chart .baseline { stroke: var(--border); stroke-width: 1; }
.chart .line { fill: none; stroke-width: 2; stroke-linejoin: round; }
.chart .s1 { stroke: var(--series-1); }
.chart .s2 { stroke: var(--series-2); }
.chart .s3 { stroke: var(--series-3); }
.chart .bar { fill: var(--series-1); }
.chart .bar:hover { opacity: 0.8; }
.chart .value-label { fill: var(--text-secondary); font-size: 10px; font-variant-numeric: tabular-nums; }
.chart .cursor { stroke: var(--text-muted); stroke-width: 1; }
.chart .hit { fill: transparent; }
.legend { display: flex; flex-wrap: wrap; gap: 14px; margin: 0 0 8px; color: var(--text-secondary); font-size: 13px; }
.legend i { display: inline-block; width: 14px; height: 3px; border-radius: 2px; margin-right: 6px; vertical-align: middle; }
.legend .k1 { background: var(--series-1); }
.legend .k2 { background: var(--series-2); }
.legend .k3 { background: var(--series-3); }
.dist h3 { font-size: 12px; font-weight: 600; color: var(--text-secondary); margin: 10px 0 6px; text-transform: uppercase; letter-spacing: .04em; }
.row { display: grid; grid-template-columns: minmax(0, 9em) 1fr auto; gap: 8px; align-items: center; margin: 4px 0; font-size: 13px; }
.row .name { overflow: hidden; text-overflow: ellipsis; white-space: nowrap; color: var(--text-primary); }
.row .track { height: 8px; border-radius: 4px; background: var(--grid); overflow: hidden; }
.row .fill { display: block; height: 100%; border-radius: 4px; background: var(--series-1); }
.row .count { font-variant-numeric: tabular-nums; color: var(--text-secondary); }
.empty { color: var(--text-muted); font-size: 13px; margin: 4px 0; }
.scroll { overflow-x: auto; }
table { border-collapse: collapse; width: 100%; font-size: 13px; font-variant-numeric: tabular-nums; }
th, td { padding: 6px 8px; text-align: right; border-bottom: 1px solid var(--grid); white-space: nowrap; }
th:first-child, td:first-child { text-align: left; }
th { color: var(--text-secondary); font-weight: 600; }
tr.live td { color: var(--text-primary); font-weight: 600; }
details summary { cursor: pointer; font-weight: 600; }
.tabs { display: flex; flex-wrap: wrap; gap: 6px; align-items: center; margin: 0 0 16px; border-bottom: 1px solid var(--border); }
.tabs button[role="tab"] { background: transparent; color: var(--text-secondary); border: 0; border-bottom: 3px solid transparent; border-radius: 0; padding: 8px 14px; }
.tabs button[role="tab"][aria-selected="true"] { color: var(--text-primary); border-bottom-color: var(--accent); font-weight: 600; }
.tabs .quiet { margin-left: auto; }
.bug-feedback { margin: 0 0 24px; }
.bug-feedback-state { margin: 0 0 8px; font-weight: 600; }
.bug-feedback .bug-facts { margin: 0; }
#bug-list td.col-feedback { white-space: normal; min-width: 9em; }
.tab-count { display: inline-block; min-width: 2.2em; margin-left: 4px; padding: 0 6px; border-radius: 999px; border: 1px solid var(--border); font-size: 12px; line-height: 1.5; text-align: center; font-variant-numeric: tabular-nums; color: var(--text-muted); }
.tab-count.active { background: var(--accent); border-color: var(--accent); color: #fff; font-weight: 600; }
.feedback-badge { display: inline-block; padding: 0 8px; border-radius: 999px; border: 1px solid var(--border); font-size: 12px; white-space: nowrap; color: var(--text-primary); }
.feedback-badge::before { content: ""; display: inline-block; width: 8px; height: 8px; margin-right: 6px; border-radius: 50%; background: var(--text-muted); }
.feedback-badge.fixed { border-color: var(--series-3); font-weight: 600; }
.feedback-badge.fixed::before { background: var(--series-3); }
.feedback-badge.not_fixed { border-color: var(--error); font-weight: 600; }
.feedback-badge.not_fixed::before { background: var(--error); }
.bug-detail h2 { margin: 0; }
.bug-list { max-height: 420px; overflow-y: auto; }
#bug-list th, #bug-list td { text-align: left; vertical-align: top; }
#bug-list td.col-build, #bug-list td.col-os { white-space: normal; overflow-wrap: anywhere; }
#bug-list td.col-build { max-width: 12em; }
#bug-list td.col-os { max-width: 10em; }
#bug-list td.bug-summary { white-space: normal; overflow-wrap: anywhere; width: 100%; min-width: 14em; }
@media (max-width: 1000px) {
  #bug-list .col-os { display: none; }
}
@media (max-width: 760px) {
  #bug-list .col-launcher { display: none; }
  #bug-list td.bug-summary { min-width: 10em; }
}
#bug-list tr.selected td { background: var(--grid); }
button.ticket { padding: 0; background: transparent; border: 0; color: var(--accent); text-decoration: underline; font-variant-numeric: tabular-nums; }
.bug-detail { margin-top: 16px; }
.bug-header { margin-bottom: 20px; }
.bug-close { margin-left: auto; }
.bug-detail h3 { font-size: 14px; margin: 0 0 4px; }
.bug-text { white-space: pre-wrap; overflow-wrap: anywhere; margin: 0 0 24px; }
.bug-facts { display: grid; grid-template-columns: max-content 1fr; gap: 4px 12px; margin: 0 0 24px; font-size: 13px; }
.bug-snapshot { margin-bottom: 8px; }
.bug-status-form { margin: 0 0 24px; }
.bug-status-form > .muted { margin: 4px 0 12px; }
.bug-status-form .toolbar { margin: 12px 0 0; }
.bug-status-field { display: flex; flex-direction: column; gap: 4px; margin: 0 0 12px; }
.bug-status-field[hidden] { display: none; }
.bug-status-field input { max-width: 200px; }
.bug-status-field textarea { max-width: 640px; font: inherit; }
.bug-facts dt { color: var(--text-secondary); }
.bug-facts dd { margin: 0; overflow-wrap: anywhere; }
.bug-danger { margin: 28px 0 0; padding: 16px 0 0; border-top: 1px solid var(--border); }
.bug-danger .muted { margin: 0 0 10px; }
button.danger { background: var(--error); border-color: var(--error); color: #fff; }
.backdrop { position: fixed; inset: 0; z-index: 30; display: flex; align-items: center; justify-content: center; padding: 16px; background: rgba(0, 0, 0, .5); }
.dialog { width: 100%; max-width: 420px; padding: 20px; background: var(--surface-1); border: 1px solid var(--border); border-radius: 10px; }
.dialog h2 { font-size: 17px; margin: 0 0 8px; overflow-wrap: anywhere; }
.dialog p { margin: 0 0 12px; color: var(--text-secondary); }
.dialog p.error { margin: 0 0 12px; }
.dialog-actions { display: flex; flex-wrap: wrap; justify-content: flex-end; gap: 10px; }
.bug-log { max-height: 480px; overflow: auto; margin: 0; padding: 10px; background: var(--surface-0); border: 1px solid var(--border); border-radius: 6px; font: 12px/1.45 ui-monospace, Consolas, monospace; white-space: pre; }
.bug-backtrace pre { margin: 0; overflow-x: auto; font: 12px/1.45 ui-monospace, Consolas, monospace; white-space: pre; }
.notes ul { margin: 0; padding-left: 18px; color: var(--text-secondary); font-size: 13px; }
.notes li { margin: 4px 0; }
.tip {
  position: fixed;
  pointer-events: none;
  background: var(--surface-1);
  color: var(--text-primary);
  border: 1px solid var(--border);
  border-radius: 6px;
  padding: 6px 8px;
  font-size: 12px;
  box-shadow: 0 2px 8px rgba(0, 0, 0, .15);
  z-index: 10;
  white-space: nowrap;
}
.project { display: inline-flex; align-items: center; gap: 6px; white-space: nowrap; }
.project-art { flex: none; }
.project-icon { flex: none; fill: none; stroke: currentColor; stroke-width: 1.5; stroke-linejoin: round; stroke-linecap: round; }
`;

export const ADMIN_JS = String.raw`(function () {
  'use strict';
  var KEY = 'dcp-dashboard-token';
  var VIEW_KEY = 'dcp-dashboard-view';
  var ZONE = 'America/Sao_Paulo';
  var SVG = 'http://www.w3.org/2000/svg';
  var token = '';
  var kept = false;
  var menuOpen = false;
  var deleteTicket = '';
  var deleting = false;
  var timer = null;
  var $ = function (id) { return document.getElementById(id); };
  var regionNames = null;
  try { regionNames = new Intl.DisplayNames(['en'], { type: 'region' }); } catch (e) { regionNames = null; }
  var timeLabel = new Intl.DateTimeFormat('en-GB', { timeZone: ZONE, day: 'numeric', month: 'short', hour: '2-digit', minute: '2-digit' });
  var dayLabel = new Intl.DateTimeFormat('en-GB', { timeZone: 'UTC', day: 'numeric', month: 'short' });
  var ABUSE = {
    ws_upgrade_accepted: 'WebSocket upgrades accepted', ws_upgrade_limited: 'WebSocket upgrades refused at the edge',
    ws_upgrade_ip_cap: 'WebSocket upgrades refused: too many sockets from one address', hello_accepted: 'Sign-ins accepted',
    hello_reconnect_deduped: 'Reconnects not counted as new sessions', hello_limited: 'Sign-ins refused: too many',
    room_create_accepted: 'Rooms created', room_create_limited: 'Room creations refused', room_join_limited: 'Room joins refused',
    relay_abuse_closed: 'Relay connections closed for abuse', party_report_limited: 'Party snapshots refused: too many',
    comms_report_limited: 'Comms Wheel reports refused: too many',
    public_endpoint_limited: 'Public IPv4 claims ignored: too many', incident_filed: 'Bug reports accepted', incident_dump_stored: 'Crash dumps stored',
    incident_limited: 'Bug reports refused: too many', incident_hourly_limited: 'Bug reports refused: hourly limit',
    incident_daily_limited: 'Bug reports refused: daily limit', public_lobby_limited: 'Public Lobby requests refused: too many',
    write_limited: 'Room and friend changes refused: too many', lobby_abuse_closed: 'Lobby connections closed for repeated refusals',
    ws_text_messages: 'Lobby messages handled', ws_binary_messages: 'Relay frames handled',
    ws_control_limited: 'Lobby messages refused: too many', ws_preauth_closed: 'Connections closed: too many frames before sign-in',
    relay_overrun: 'Relay frames over the sender budget', relay_invalid: 'Relay frames refused as invalid or stale',
    relay_suspended: 'Relay suspended for a sender over its budget'
  };
  var REJECTS = { lobby_protocol: 'Sign-in refused: different lobby protocol', online_protocol: 'Room join refused: different online protocol',
    story_session: 'Room join refused: client without story session support',
    save_integrity_unknown: 'Room refused: character integrity not reported (clean online required)',
    save_integrity_marked: 'Room refused: character used with gameplay cheats or Editor changes (clean online required)' };

  function readStored(key) {
    try { return sessionStorage.getItem(key) || ''; } catch (e) { return ''; }
  }
  function writeStored(key, value) {
    try { if (value) sessionStorage.setItem(key, value); else sessionStorage.removeItem(key); } catch (e) { /* storage blocked */ }
  }
  function storeToken(value) {
    writeStored(KEY, value);
    kept = Boolean(value) && readStored(KEY) === value;
    if (!kept) writeStored(VIEW_KEY, '');
  }

  function el(tag, cls, text) {
    var node = document.createElement(tag);
    if (cls) node.className = cls;
    if (text !== undefined) node.textContent = text;
    return node;
  }
  function svg(tag, attrs) {
    var node = document.createElementNS(SVG, tag);
    for (var k in attrs) node.setAttribute(k, attrs[k]);
    return node;
  }
  function clear(node) { while (node.firstChild) node.removeChild(node.firstChild); }
  function fmt(n) { return Number(n || 0).toLocaleString('en-US'); }
  function dayText(day) { return dayLabel.format(new Date(day + 'T12:00:00Z')); }
  function countryText(code) {
    if (code === 'Unknown' || code === 'Other' || !regionNames) return code;
    try { return code + ' · ' + regionNames.of(code); } catch (e) { return code; }
  }

  function AuthError() {}

  function request(path, body, method) {
    return fetch(path, { method: method || (body ? 'POST' : 'GET'), body: body, headers: { Authorization: 'Bearer ' + token }, cache: 'no-store', credentials: 'omit' })
      .then(function (r) {
        if (r.status === 401) throw new AuthError();
        if (!r.ok) {
          var failure = new Error('The service answered ' + r.status + '.');
          failure.status = r.status;
          throw failure;
        }
        return r;
      });
  }
  function api(path) {
    return request(path).then(function (r) { return r.json(); });
  }

  var tip = $('tip');
  function showTip(event, lines) {
    clear(tip);
    lines.forEach(function (line, i) { tip.appendChild(el('div', i ? '' : 'tip-head', line)); });
    tip.hidden = false;
    var x = event.clientX + 14;
    var y = event.clientY + 14;
    var w = tip.offsetWidth;
    var h = tip.offsetHeight;
    if (x + w > window.innerWidth - 8) x = event.clientX - w - 14;
    if (y + h > window.innerHeight - 8) y = event.clientY - h - 14;
    tip.style.left = Math.max(8, x) + 'px';
    tip.style.top = Math.max(8, y) + 'px';
  }
  function hideTip() { tip.hidden = true; }

  Array.prototype.forEach.call(document.querySelectorAll('.card[data-help]'), function (card) {
    var help = card.getAttribute('data-help');
    card.addEventListener('mousemove', function (event) { showTip(event, [help]); });
    card.addEventListener('mouseleave', hideTip);
    card.addEventListener('focus', function () {
      var box = card.getBoundingClientRect();
      showTip({ clientX: box.left, clientY: box.bottom - 14 }, [help]);
    });
    card.addEventListener('blur', hideTip);
  });

  function niceMax(v) {
    if (v <= 4) return 4;
    var p = Math.pow(10, Math.floor(Math.log10(v)));
    var steps = [1, 2, 2.5, 5, 10];
    for (var i = 0; i < steps.length; i++) if (steps[i] * p >= v) return steps[i] * p;
    return 10 * p;
  }

  function frame(width, height, max, pad) {
    var root = svg('svg', { viewBox: '0 0 ' + width + ' ' + height, role: 'img' });
    for (var i = 0; i <= 4; i++) {
      var y = pad.top + (height - pad.top - pad.bottom) * (1 - i / 4);
      root.appendChild(svg('line', { x1: pad.left, x2: width - pad.right, y1: y, y2: y, 'class': i ? 'gridline' : 'baseline' }));
      var label = svg('text', { x: pad.left - 6, y: y + 4, 'text-anchor': 'end', 'class': 'axis' });
      label.textContent = fmt(Math.round(max * i / 4));
      root.appendChild(label);
    }
    return root;
  }

  var SERIES = [
    { key: 'online', label: 'Online', cls: 's1', key_cls: 'k1' },
    { key: 'in_rooms', label: 'In rooms', cls: 's2', key_cls: 'k2' },
    { key: 'rooms', label: 'Open rooms', cls: 's3', key_cls: 'k3' }
  ];

  function usageChart(node, history) {
    clear(node);
    var samples = history.samples;
    if (!samples.length) { node.appendChild(el('p', 'empty', 'No samples in this range yet.')); return; }
    var step = history.sample_ms;
    var byBucket = {};
    samples.forEach(function (s) { byBucket[s.bucket] = s; });
    var start = samples[0].bucket;
    var end = Math.max(samples[samples.length - 1].bucket, history.generated - (history.generated % step));
    var points = [];
    for (var b = start; b <= end; b += step) points.push(byBucket[b] || { bucket: b, online: 0, in_rooms: 0, rooms: 0 });
    var legend = el('div', 'legend');
    SERIES.forEach(function (s) {
      var item = el('span');
      item.appendChild(el('i', s.key_cls));
      item.appendChild(document.createTextNode(s.label));
      legend.appendChild(item);
    });
    node.appendChild(legend);
    var W = 900, H = 260, pad = { top: 10, right: 12, bottom: 26, left: 44 };
    var max = niceMax(Math.max.apply(null, points.map(function (p) { return Math.max(p.online, p.in_rooms, p.rooms); })));
    var root = frame(W, H, max, pad);
    var plotW = W - pad.left - pad.right;
    var plotH = H - pad.top - pad.bottom;
    var n = points.length;
    var xAt = function (i) { return pad.left + (n === 1 ? plotW / 2 : plotW * i / (n - 1)); };
    var yAt = function (v) { return pad.top + plotH * (1 - v / max); };
    var ticks = Math.min(6, n);
    for (var t = 0; t < ticks; t++) {
      var i = ticks === 1 ? 0 : Math.round((n - 1) * t / (ticks - 1));
      var label = svg('text', { x: xAt(i), y: H - 8, 'text-anchor': t === 0 ? 'start' : t === ticks - 1 ? 'end' : 'middle', 'class': 'axis' });
      label.textContent = timeLabel.format(points[i].bucket);
      root.appendChild(label);
    }
    SERIES.slice().reverse().forEach(function (s) {
      var d = points.map(function (p, i) { return (i ? 'L' : 'M') + xAt(i).toFixed(1) + ' ' + yAt(p[s.key]).toFixed(1); }).join('');
      root.appendChild(svg('path', { d: d, 'class': 'line ' + s.cls }));
    });
    var cursor = svg('line', { y1: pad.top, y2: pad.top + plotH, 'class': 'cursor', visibility: 'hidden' });
    root.appendChild(cursor);
    var hit = svg('rect', { x: pad.left, y: pad.top, width: plotW, height: plotH, 'class': 'hit' });
    root.appendChild(hit);
    hit.addEventListener('mousemove', function (event) {
      var box = root.getBoundingClientRect();
      var x = (event.clientX - box.left) * W / box.width;
      var i = Math.max(0, Math.min(n - 1, Math.round((x - pad.left) / plotW * (n - 1))));
      cursor.setAttribute('x1', xAt(i));
      cursor.setAttribute('x2', xAt(i));
      cursor.setAttribute('visibility', 'visible');
      var p = points[i];
      showTip(event, [timeLabel.format(p.bucket)].concat(SERIES.map(function (s) { return s.label + ': ' + fmt(p[s.key]); })));
    });
    hit.addEventListener('mouseleave', function () { cursor.setAttribute('visibility', 'hidden'); hideTip(); });
    node.appendChild(root);
  }

  function barChart(node, daily, key, metric) {
    clear(node);
    var W = 900, H = 200, pad = { top: 22, right: 12, bottom: 26, left: 44 };
    var labelled = daily.length <= 30;
    var max = niceMax(Math.max.apply(null, daily.map(function (d) { return d[key]; })));
    var root = frame(W, H, max, pad);
    var plotW = W - pad.left - pad.right;
    var plotH = H - pad.top - pad.bottom;
    var slot = plotW / daily.length;
    var gap = Math.min(2, slot * 0.2);
    daily.forEach(function (d, i) {
      var h = plotH * d[key] / max;
      var x = pad.left + slot * i + gap / 2;
      var w = Math.max(1, slot - gap);
      if (h > 0) {
        var r = Math.min(4, w / 2, h);
        var y = pad.top + plotH - h;
        var path = 'M' + x + ' ' + (pad.top + plotH) + 'V' + (y + r) + 'Q' + x + ' ' + y + ' ' + (x + r) + ' ' + y +
          'H' + (x + w - r) + 'Q' + (x + w) + ' ' + y + ' ' + (x + w) + ' ' + (y + r) + 'V' + (pad.top + plotH) + 'Z';
        root.appendChild(svg('path', { d: path, 'class': 'bar' }));
        if (labelled) {
          var value = svg('text', { x: x + w / 2, y: y - 5, 'text-anchor': 'middle', 'class': 'value-label' });
          value.textContent = fmt(d[key]);
          root.appendChild(value);
        }
      }
      var hit = svg('rect', { x: pad.left + slot * i, y: pad.top, width: slot, height: plotH, 'class': 'hit' });
      hit.addEventListener('mousemove', function (event) { showTip(event, [dayText(d.day), metric + ': ' + fmt(d[key])]); });
      hit.addEventListener('mouseleave', hideTip);
      root.appendChild(hit);
    });
    var ticks = Math.min(6, daily.length);
    for (var t = 0; t < ticks; t++) {
      var i = ticks === 1 ? 0 : Math.round((daily.length - 1) * t / (ticks - 1));
      var label = svg('text', { x: pad.left + slot * (i + 0.5), y: H - 8, 'text-anchor': 'middle', 'class': 'axis' });
      label.textContent = dayText(daily[i].day);
      root.appendChild(label);
    }
    node.appendChild(root);
  }

  function rows(node, title, items, name) {
    var box = el('div', 'dist');
    box.appendChild(el('h3', '', title));
    var total = items.reduce(function (a, b) { return a + b.count; }, 0);
    if (!(total > 0)) {
      box.appendChild(el('p', 'empty', 'No data yet'));
      node.appendChild(box);
      return;
    }
    var top = Math.max.apply(null, items.map(function (i) { return i.count; }));
    items.slice(0, 12).forEach(function (item) {
      var row = el('div', 'row');
      var label = name ? name(item.value) : item.value;
      row.appendChild(el('span', 'name', label)).title = label;
      var track = el('span', 'track');
      var fill = el('span', 'fill');
      fill.style.width = (item.count > 0 ? Math.max(2, 100 * item.count / top) : 0) + '%';
      track.appendChild(fill);
      row.appendChild(track);
      row.appendChild(el('span', 'count', fmt(item.count) + ' · ' + Math.round(100 * item.count / total) + '%'));
      box.appendChild(row);
    });
    if (items.length > 12) box.appendChild(el('p', 'empty', (items.length - 12) + ' more not shown'));
    node.appendChild(box);
  }

  function distribution(id, live, range, days, name) {
    var node = $(id);
    clear(node);
    rows(node, 'Now · players online', live, name);
    rows(node, 'Sessions · last ' + days + ' days', range, name);
  }

  function table(node, head, body, rowClass, columns) {
    clear(node);
    var thead = el('thead');
    var tr = el('tr');
    head.forEach(function (h, i) { tr.appendChild(el('th', columns ? columns[i] : '', h)); });
    thead.appendChild(tr);
    node.appendChild(thead);
    var tbody = el('tbody');
    body.forEach(function (cells, i) {
      var row = el('tr', rowClass ? rowClass(i) : '');
      cells.forEach(function (c, i) {
        var td = typeof c === 'string' ? el('td', '', c) : c;
        if (columns && columns[i]) td.className = td.className ? td.className + ' ' + columns[i] : columns[i];
        row.appendChild(td);
      });
      tbody.appendChild(row);
    });
    node.appendChild(tbody);
  }

  function changeCell(c) {
    var td = el('td');
    if (c.change === null) { td.textContent = c.current > 0 ? 'new' : '-'; return td; }
    var diff = c.current - c.previous;
    td.className = diff > 0 ? 'up' : diff < 0 ? 'down' : '';
    td.textContent = (diff > 0 ? '+' : '') + fmt(diff) + ' (' + (c.change > 0 ? '+' : '') + c.change + '%)';
    return td;
  }

  var COMPARE = [['sessions', 'Sessions'], ['rooms_created', 'Rooms created'], ['room_joins', 'Successful joins'],
    ['rooms_with_guest', 'Rooms with a guest'], ['peak_online', 'Peak online'], ['peak_in_rooms', 'Peak in rooms']];

  function shiftDay(day, offset) {
    var date = new Date(day + 'T12:00:00Z');
    date.setUTCDate(date.getUTCDate() + offset);
    return date.toISOString().slice(0, 10);
  }

  function comparison(history) {
    $('compare-note').textContent = history.first + ' to ' + history.last + ' compared with ' + shiftDay(history.first, -history.days) +
      ' to ' + shiftDay(history.first, -1) + '.';
    table($('compare'), ['Metric', 'This period', 'Previous period', 'Change'], COMPARE.map(function (m) {
      var c = history.comparison[m[0]];
      return [m[1], fmt(c.current), fmt(c.previous), changeCell(c)];
    }));
  }

  function card(label, value, detail) {
    var node = el('div', 'card');
    node.appendChild(el('span', 'label', label));
    node.appendChild(el('span', 'value', value));
    if (detail) node.appendChild(el('span', 'detail', detail));
    return node;
  }

  function share(part, whole) { return whole > 0 ? Math.round(100 * part / whole) + '%' : '–'; }
  function sum(items, names) {
    return items.reduce(function (a, i) { return names.indexOf(i.value) >= 0 ? a + i.count : a; }, 0);
  }

  var OCCUPANCY = { '1': '1 player', '2': '2 players', '3': '3 players', '4': '4 players' };
  var LIFETIME = { under_1m: 'Under 1 minute', '1_5m': '1 to 5 minutes', '5_15m': '5 to 15 minutes', '15_60m': '15 to 60 minutes',
    over_1h: 'Over 1 hour' };

  function ordered(items, order) {
    return Object.keys(order).map(function (k) {
      var found = items.filter(function (i) { return i.value === k; })[0];
      return { value: k, count: found ? found.count : 0 };
    });
  }

  function activity(history) {
    var t = history.totals;
    var node = $('activity');
    clear(node);
    var without = t.rooms_closed - t.rooms_with_guest;
    var average = t.rooms_closed > 0 ? (t.party_total / t.rooms_closed).toFixed(2) : '–';
    node.appendChild(card('Rooms created', fmt(t.rooms_created)));
    node.appendChild(card('Successful joins', fmt(t.room_joins)));
    node.appendChild(card('Rooms with a guest', fmt(t.rooms_with_guest) + ' · ' + share(t.rooms_with_guest, t.rooms_closed)));
    node.appendChild(card('Rooms without a guest', fmt(without) + ' · ' + share(without, t.rooms_closed)));
    node.appendChild(card('Average largest party', average));
    var joins = ' Joins are successful room joins, not players: a player entering several rooms counts each time.';
    $('activity-note').textContent = t.rooms_closed > 0
      ? 'Last ' + history.days + ' days. Guest shares and the average count rooms that ended (' + fmt(t.rooms_closed) + ').' + joins
      : 'Room lifecycle statistics begin as rooms end.' + joins;
    var occ = $('d-occupancy');
    var life = $('d-lifetime');
    clear(occ);
    clear(life);
    rows(occ, 'Largest party reached', ordered(history.dimensions.occupancy, OCCUPANCY), function (v) { return OCCUPANCY[v]; });
    rows(life, 'Room lifetime', ordered(history.dimensions.lifetime, LIFETIME), function (v) { return LIFETIME[v]; });
    platformRooms(history);
    difficultyRooms(history);
  }

  function platformRooms(history) {
    var t = history.totals;
    var mixes = history.dimensions.platform_mix || [];
    var classified = total(mixes);
    var since = history.platform_mix_first_day || null;
    var cards = $('platform-cards');
    var mix = $('d-mix');
    clear(cards);
    clear(mix);
    var began = since ? ' Platform tracking began on ' + since + '; earlier rooms are not part of these counts.' : '';
    if (classified === 0) {
      $('platform-note').textContent = since ? 'No data yet in the last ' + history.days + ' days.' + began
        : 'No data yet: platform mixes are counted as multiplayer rooms end, from the first one after this version was deployed.';
      return;
    }
    $('platform-note').textContent = 'Last ' + history.days + ' days, multiplayer rooms that ended (' + fmt(classified) + '). ' +
      'Used relay means the relay carried at least one frame of the room; a room can also have been direct.' + began;
    cards.appendChild(card('Cross-platform rooms', fmt(t.rooms_cross_platform) + ' · ' + share(t.rooms_cross_platform, classified)));
    cards.appendChild(card('Rooms that stayed direct', fmt(Math.max(0, t.rooms_with_guest - t.rooms_relayed)) + ' · ' +
      share(Math.max(0, t.rooms_with_guest - t.rooms_relayed), t.rooms_with_guest)));
    cards.appendChild(card('Rooms that used relay', fmt(t.rooms_relayed) + ' · ' + share(t.rooms_relayed, t.rooms_with_guest)));
    cards.appendChild(card('Android multiplayer rooms', fmt(t.rooms_android) + ' · ' + share(t.rooms_android, classified)));
    cards.appendChild(card('Android cross-platform rooms', fmt(t.rooms_android_cross)));
    cards.appendChild(card('PC \u2194 Android rooms', fmt(t.rooms_android_pc)));
    cards.appendChild(card('Android rooms that used relay', fmt(t.rooms_android_relayed) + ' · ' + share(t.rooms_android_relayed, t.rooms_android)));
    cards.appendChild(card('Android cross-platform rooms that used relay',
      fmt(t.rooms_android_cross_relayed) + ' · ' + share(t.rooms_android_cross_relayed, t.rooms_android_cross)));
    table(mix, ['Platforms in a room', 'Rooms', 'Share'], mixes.map(function (m) {
      return [m.value.split('+').join(' + '), fmt(m.count), share(m.count, classified)];
    }));
  }

  var DIFFICULTY = { normal: 'Normal', hard: 'Hard', infernal: 'Infernal', ultimate: 'Ultimate' };

  function difficultyRooms(history) {
    var known = history.dimensions.difficulty || [];
    var counted = total(known);
    var eligible = Math.max(history.totals.rooms_with_guest, counted);
    var unknown = eligible - counted;
    var since = history.difficulty_first_day || null;
    var node = $('d-difficulty');
    clear(node);
    var began = since ? ' Difficulty reporting began on ' + since + '; earlier rooms and older game versions appear as unknown.' : '';
    $('difficulty-note').textContent = 'Last ' + history.days + ' days, multiplayer rooms that ended and reported the host character difficulty' +
      (counted > 0 ? ' (' + fmt(counted) + '). Percentages are of these rooms.' : '.') + began;
    $('difficulty-unknown').textContent = unknown > 0
      ? 'Unknown: ' + fmt(unknown) + ' of ' + fmt(eligible) + ' multiplayer rooms did not report a difficulty.' : '';
    $('difficulty-unknown').hidden = unknown <= 0;
    rows(node, 'Room difficulty', ordered(known, DIFFICULTY), function (v) { return DIFFICULTY[v]; });
  }

  var CHARACTERS = { Fighter: 'Fighter', Amazon: 'Amazon', Dwarf: 'Dwarf', Elf: 'Elf', Wizard: 'Wizard', Sorceress: 'Sorceress' };
  var PARTY_SIZE = { '1': '1 player', '2': '2 players', '3': '3 players', '4': '4 players' };

  function total(items) { return items.reduce(function (a, i) { return a + i.count; }, 0); }

  function parties(history) {
    var d = history.dimensions;
    var sizes = d.party_size || [];
    var reports = total(sizes);
    var since = history.party_first_day || null;
    var note = $('party-note');
    var cards = $('party-cards');
    clear(cards);
    if (reports > 0) {
      var seats = sizes.reduce(function (a, i) { return a + Number(i.value) * i.count; }, 0);
      var repeated = sum(d.party_duplicate || [], ['yes']);
      cards.appendChild(card('Parties reported', fmt(reports)));
      cards.appendChild(card('Average party size', (seats / reports).toFixed(2)));
      cards.appendChild(card('With repeated classes', fmt(repeated) + ' · ' + share(repeated, reports)));
      note.textContent = 'Last ' + history.days + ' days.' + (since ? ' Reporting began on ' + since + '; earlier rooms are not part of these counts.' : '');
    } else if (since) {
      note.textContent = 'No data yet in the last ' + history.days + ' days. The first party snapshot was reported on ' + since + '.';
    } else {
      note.textContent = 'No data yet. No game version has reported party snapshots to this service.';
    }
    var characters = $('d-character');
    var hosts = $('d-host');
    var size = $('d-party-size');
    var compositions = $('d-composition');
    [characters, hosts, size, compositions].forEach(clear);
    rows(characters, 'Characters in parties', ordered(d.character || [], CHARACTERS));
    rows(hosts, 'Host character', ordered(d.host_character || [], CHARACTERS));
    rows(size, 'Party size', ordered(sizes, PARTY_SIZE), function (v) { return PARTY_SIZE[v]; });
    rows(compositions, 'Most common compositions · top 12', d.party_composition || [], function (v) { return v.split('+').join(' + '); });
  }

  function ageText(ms) {
    var minutes = Math.floor(Number(ms || 0) / 60000);
    if (minutes < 1) return 'under 1 min';
    return minutes < 60 ? minutes + ' min' : Math.floor(minutes / 60) + ' h ' + (minutes % 60) + ' min';
  }

  function storyStatus(user) {
    var a = user.active;
    if (!a) return 'Not playing';
    return 'Playing now · ' + a.role + ' · ' + a.members + (a.members === 1 ? ' player' : ' players') + ' · ' + ageText(a.age_ms);
  }

  function story(data) {
    var live = $('story-live');
    var totals = $('story-totals');
    var note = $('story-note');
    var usersNote = $('story-users-note');
    [live, totals].forEach(clear);
    if (!data) {
      note.textContent = 'The service has not reported Early Story Online yet.';
      usersNote.textContent = '';
      clear($('story-users'));
      return;
    }
    live.appendChild(card('Early Story rooms', fmt(data.live.rooms)));
    live.appendChild(card('Early Story parties', fmt(data.live.parties)));
    live.appendChild(card('Waiting for player', fmt(data.live.waiting)));
    live.appendChild(card('Early Story players', fmt(data.live.players)));
    totals.appendChild(card('Parties created', fmt(data.totals.rooms_created)));
    totals.appendChild(card('Guest joins', fmt(data.totals.guest_joins)));
    totals.appendChild(card('Sessions', fmt(data.totals.sessions)));
    totals.appendChild(card('Unique users', fmt(data.totals.users)));
    note.textContent = 'Rooms, parties (two or more connected players), waiting rooms (one) and players are live. Totals count from ' +
      timeLabel.format(data.since) + ' (Sao Paulo), when this was first started; earlier use is not known. Parties created are story rooms hosted, ' +
      'guest joins are successful joins of a story room (leaving and rejoining counts again), and sessions are accounts taking part in a room, once per room as host or guest.';
    usersNote.textContent = data.users.length
      ? 'The 10 most recent users: accounts that hosted or joined a story room, playing now first. Enabling the option alone is not use.'
      : 'No Early Story Online session has been recorded yet.';
    var users = data.users.slice().sort(function (a, b) {
      return (b.active ? 1 : 0) - (a.active ? 1 : 0) || b.last_used - a.last_used;
    }).slice(0, 10);
    var node = $('story-users');
    if (!users.length) { clear(node); return; }
    table(node, ['Online Name', 'Account ID', 'Role', 'Sessions', 'Last Used', 'Status'], users.map(function (u) {
      return [u.name || '–', u.account, u.role, fmt(u.sessions), timeLabel.format(u.last_used), storyStatus(u)];
    }), function (i) { return users[i].active ? 'live' : ''; });
  }

  function boss(data) {
    var live = $('boss-live');
    var totals = $('boss-totals');
    var note = $('boss-note');
    var topNote = $('boss-top-note');
    [live, totals].forEach(clear);
    if (!data) {
      note.textContent = 'The service has not reported Boss Battle Online yet.';
      topNote.textContent = '';
      clear($('boss-top'));
      return;
    }
    live.appendChild(card('Boss Battle parties', fmt(data.live.parties)));
    live.appendChild(card('Waiting for player', fmt(data.live.waiting)));
    live.appendChild(card('Boss Battle players', fmt(data.live.players)));
    totals.appendChild(card('Parties created', fmt(data.totals.parties_created)));
    totals.appendChild(card('Boss plays', fmt(data.totals.plays)));
    totals.appendChild(card('Unique users', fmt(data.totals.users)));
    note.textContent = 'Parties (two or more connected players), waiting rooms (one) and players are live. Totals count from ' +
      timeLabel.format(data.since) + ' (Sao Paulo), when this was first started; earlier use is not known. Parties created are Boss Battle rooms ' +
      'that reached two connected players, once per room however often players come and go. A boss play is one boss started by a host in an online ' +
      'Boss Battle room; republished state and guests do not count again, and each boss of Fight All counts. Unique users are accounts that were in a party.';
    if (data.stats_write_failures) {
      note.textContent += ' ' + fmt(data.stats_write_failures) + ' statistics write(s) failed since the service last started; see the Worker log.';
    }
    var top = data.top.slice(0, 10);
    topNote.textContent = top.length ? 'The 10 most played bosses.' : 'No Boss Battle Online boss has been played yet.';
    var node = $('boss-top');
    if (!top.length) { clear(node); return; }
    table(node, ['Rank', 'Boss', 'Plays'], top.map(function (b) { return [String(b.rank), b.name, fmt(b.plays)]; }));
  }

  var bossResults = null;
  var PERIOD_SPAN = { day: 864e5, week: 7 * 864e5, month: 30 * 864e5, all: null };
  var MODE_NAMES = { solo: 'Solo', solo_npc: 'Solo with NPCs', local_coop: 'Local Co-op', online_coop: 'Online Co-op', unknown: 'Unknown' };
  var REASON_NAMES = { cheat_active: 'Cheat on at the start', cheat_used: 'Cheat used during the fight',
    timing_unknown: 'No comparable time', timing_implausible: 'Time faster than the clock', other: 'Other' };

  function ratio(r) { return r === null || r === undefined ? '–' : (Math.round(r * 1000) / 10) + '%'; }

  function nothing(node, text) {
    clear(node);
    var body = el('tbody');
    var tr = el('tr');
    tr.appendChild(el('td', 'muted', text));
    body.appendChild(tr);
    node.appendChild(body);
  }

  function trophies(data) {
    var cards = $('tr-cards');
    clear(cards);
    if (!data) {
      $('tr-note').textContent = 'The service has not reported trophy collections: an older Worker, or a read failed.';
      nothing($('tr-top'), 'No data.');
      return;
    }
    var main = data.main;
    $('tr-note').textContent = (main ? 'Set ' + main.np + '. ' : '') + 'Stored collections include players whose Leaderboard ' +
      'Participation is off; public ones do not. Last sync: ' + (data.last_sync ? new Date(data.last_sync).toISOString() : 'never') + '.';
    [['Trophy Collections Synced', fmt(data.collections_stored)], ['Public Collections', fmt(data.collections_public)],
      ['Participating Players', fmt(data.participating_players)], ['Total Shared Trophies', fmt(data.shared_trophies)],
      ['Clean Trophy Unlocks', fmt(data.clean_unlocks)], ['Platinum Players', main ? fmt(main.platinum_players) : '–'],
      ['Average Completion', main ? ratio(main.average_completion) : '–'], ['Sync Failures (30 days)', fmt(data.sync_failures)]]
      .forEach(function (c) { cards.appendChild(card(c[0], c[1])); });
    if (!main || !main.top.length) { nothing($('tr-top'), 'No trophy has been shared yet.'); return; }
    table($('tr-top'), ['Trophy', 'Grade', 'Players', 'Share', 'Clean unlocks'], main.top.map(function (t) {
      return ['#' + t.trophy, t.grade, fmt(t.players), ratio(t.rate), fmt(t.ranked_unlocks)];
    }));
  }

  // Exceptions of leaderboards reads by operation (error:<op>:<message>), newest day first.
  function leaderboardErrors(list) {
    if (!list || !list.length) { nothing($('lb-errors'), list ? 'No leaderboards read failed.' : 'No data.'); return; }
    table($('lb-errors'), ['Operation and error', 'Count', 'Last day'], list.map(function (e) {
      return [e.error, fmt(e.n), e.last_day];
    }));
  }

  // Amounts arrive as decimal strings so 64-bit totals keep every digit; null is a figure with no record yet.
  function bigAmount(value) {
    if (value === null || value === undefined) return '–';
    return String(value).replace(/\B(?=(\d{3})+(?!\d))/g, ',');
  }

  var COMBAT_REASONS = { batch: 'Invalid batch (format or fields)', character: 'Invalid character or amounts',
    class: 'Class does not match the synced character', integrity: 'Character not clean (Character Integrity)',
    overflow: 'Total would overflow' };

  function combat(data) {
    var cards = $('cb-cards');
    var batches = $('cb-batches');
    [cards, batches].forEach(clear);
    if (!data) {
      $('cb-note').textContent = 'The service has not reported Combat Statistics: an older Worker, or a read failed.';
      $('cb-batches-note').textContent = '';
      ['cb-classes', 'cb-reasons'].forEach(function (id) { clear($(id)); });
      return;
    }
    $('cb-note').textContent = 'Every accepted combat record, public or not: clean, cleared solo and local co-op adventures. ' +
      'Last accepted batch: ' + (data.last_accepted ? new Date(data.last_accepted).toISOString() : 'none yet') + '.';
    [['Combat Participants', fmt(data.participants)], ['Characters with Combat Records', fmt(data.characters)],
      ['Total Damage', bigAmount(data.total_damage)], ['Highest Hit', bigAmount(data.highest_hit)],
      ['Enemies Defeated', bigAmount(data.enemies_defeated)], ['Critical Hits', bigAmount(data.critical_hits)],
      ['Damage Taken', bigAmount(data.damage_taken)], ['Accepted Batches', fmt(data.accepted_batches)]]
      .forEach(function (c) { cards.appendChild(card(c[0], c[1])); });
    if (!data.classes.length) nothing($('cb-classes'), 'No combat record yet.');
    else {
      table($('cb-classes'), ['Class', 'Characters', 'Total Damage', 'Highest Hit', 'Enemies Defeated', 'Critical Hits',
        'Damage Taken'], data.classes.map(function (c) {
        return [c.class, fmt(c.characters), bigAmount(c.total_damage), bigAmount(c.highest_hit), bigAmount(c.enemies_defeated),
          bigAmount(c.critical_hits), bigAmount(c.damage_taken)];
      }));
    }
    var b = data.batches;
    if (!b || !b.since) {
      $('cb-batches-note').textContent = 'No combat batch has reached this Worker version yet; answers are counted from ' +
        'the first one, for the last 30 days.';
      nothing($('cb-reasons'), 'No refused batch.');
      return;
    }
    $('cb-batches-note').textContent = 'Batch answers since ' + b.since + ' (kept 30 days). Retry waits for the character sync; ' +
      'Not Participating is a client whose Leaderboard Participation is off.';
    [['Total Combat Batches', fmt(b.accepted + b.duplicate + b.retry + b.rejected)], ['Accepted Batches', fmt(b.accepted)],
      ['Rejected Batches', fmt(b.rejected)], ['Duplicate Batches', fmt(b.duplicate)], ['Waiting for Sync', fmt(b.retry)],
      ['Not Participating', fmt(b.not_participating)]]
      .forEach(function (c) { batches.appendChild(card(c[0], c[1])); });
    if (!b.reasons.length) { nothing($('cb-reasons'), 'No refused batch.'); return; }
    table($('cb-reasons'), ['Refused because', 'Batches'], b.reasons.map(function (r) {
      return [COMBAT_REASONS[r.reason] || r.reason, fmt(r.n)];
    }));
  }

  function bossTelemetry(data) {
    if (data !== undefined) bossResults = data;
    data = bossResults;
    var cards = $('bt-cards');
    var health = $('bt-health');
    [cards, health].forEach(clear);
    var ids = ['bt-played', 'bt-defeated', 'bt-hardest', 'bt-classes', 'bt-modes', 'bt-fight-all', 'bt-integrity', 'bt-health-detail'];
    if (!data) {
      $('bt-note').textContent = 'The service has not reported shared Boss Battle results: an older Worker, or a statistics read failed.';
      $('bt-hardest-note').textContent = '';
      $('bt-health-note').textContent = '';
      ids.forEach(function (id) { clear($(id)); });
      return;
    }
    var period = data.periods[$('bt-period').value] ? $('bt-period').value : 'month';
    var p = data.periods[period];
    var span = PERIOD_SPAN[period];
    var partial = span === null || data.now - span < data.since;
    $('bt-note').textContent = 'Results shared by players who turned on Share Boss Battle Statistics, solo or multiplayer, with or ' +
      'without Online Play. Recorded from ' + timeLabel.format(data.since) + ' (Sao Paulo); nothing before that exists, so ' +
      (partial ? 'this period is partial and a zero can mean the metric did not exist yet. ' : 'this period is complete. ') +
      'Boss Attempts are fights that became playable. Win Rate = wins / (wins + defeats); quits, interrupted and unknown ' +
      'results are left out of it and shown apart. Bosses Defeated counts each player win; an online fight won by four ' +
      'players is one Online Fight Won. Times use timing version ' + data.timing + ' (simulation ticks, the same at every frame rate).';
    [['Unique Boss Battle Players', fmt(p.players.unique)], ['Solo Players', fmt(p.players.solo)],
      ['Multiplayer Players', fmt(p.players.multi)], ['Boss Attempts', fmt(p.attempts)], ['Bosses Defeated', fmt(p.wins)],
      ['Defeats', fmt(p.deaths)], ['Quits', fmt(p.quits)], ['Abandoned Attempts', fmt(p.interrupted + p.unknown)],
      ['Win Rate', ratio(p.win_rate)], ['Online Fights Won', fmt(p.encounters.online_won)],
      ['Fight All Runs', fmt(p.fight_all.runs)], ['Fight All Clears', fmt(p.fight_all.clears)],
      ['Clean Results', fmt(p.integrity.clean)], ['Ineligible Results', fmt(p.ineligible)],
      ['Unknown Integrity Results', fmt(p.integrity.unknown)]].forEach(function (c) { cards.appendChild(card(c[0], c[1])); });
    if (p.most_played.length) {
      table($('bt-played'), ['Boss', 'Attempts', 'Players'], p.most_played.map(function (b) { return [b.name, fmt(b.attempts), fmt(b.players)]; }));
    } else nothing($('bt-played'), 'No attempt in this period.');
    if (p.most_defeated.length) {
      table($('bt-defeated'), ['Boss', 'Wins'], p.most_defeated.map(function (b) { return [b.name, fmt(b.wins)]; }));
    } else nothing($('bt-defeated'), 'No win in this period.');
    $('bt-hardest-note').textContent = 'Lowest win rate among bosses with at least ' + data.hardest_min_sample +
      ' concluded results (wins + defeats); fewer is not enough to call a boss hard.';
    if (p.hardest.length) {
      table($('bt-hardest'), ['Boss', 'Attempts', 'Deaths', 'Win Rate', 'Sample Size'], p.hardest.map(function (b) {
        return [b.name, fmt(b.attempts), fmt(b.deaths), ratio(b.win_rate), fmt(b.wins + b.deaths)];
      }));
    } else nothing($('bt-hardest'), 'No boss has enough concluded results in this period.');
    table($('bt-classes'), ['Class', 'Attempts', 'Share'], p.classes.slice().sort(function (a, b) { return b.attempts - a.attempts; })
      .map(function (c) { return [c.name, fmt(c.attempts), share(c.attempts, p.attempts)]; }));
    table($('bt-modes'), ['Mode', 'Attempts', 'Share'], ['solo', 'solo_npc', 'local_coop', 'online_coop', 'unknown'].map(function (name) {
      var m = p.modes.filter(function (x) { return x.mode === name; })[0];
      return [MODE_NAMES[name], fmt(m.attempts), share(m.attempts, p.attempts)];
    }));
    var fa = p.fight_all;
    table($('bt-fight-all'), ['Runs', 'Clears', 'Deaths', 'Quits', 'Interrupted', 'Completion Rate', 'Average Progress', 'Best Progress'],
      [[fmt(fa.runs), fmt(fa.clears), fmt(fa.deaths), fmt(fa.quits), fmt(fa.interrupted), ratio(fa.completion_rate),
        fa.average_progress === null ? '–' : (Math.round(fa.average_progress * 10) / 10) + ' / 20',
        fa.best_progress === null ? '–' : fa.best_progress + ' / 20']]);
    var rows = [['Clean', p.integrity.clean], ['Cheats Used', p.integrity.cheat], ['Editor Used', p.integrity.editor],
      ['Cheats & Editor Used', p.integrity.both], ['Unknown', p.integrity.unknown]].map(function (r) { return ['Character: ' + r[0], fmt(r[1])]; });
    Object.keys(REASON_NAMES).forEach(function (k) { rows.push([REASON_NAMES[k], fmt(p.reasons[k])]); });
    table($('bt-integrity'), ['Integrity', 'Attempts'], rows);
    var h = data.health;
    $('bt-health-note').textContent = 'Deliveries over the last ' + h.days + ' days, whatever the period above. Received with nothing ' +
      'accepted means clients reach the service and it refuses them; nothing received means no client is sending.';
    [['Events Received', fmt(h.received)], ['Accepted', fmt(h.accepted)], ['Duplicates Ignored', fmt(h.duplicates)],
      ['Rejected', fmt(h.rejected)], ['Late Deliveries', fmt(h.late)],
      ['Last Event', h.last_event ? timeLabel.format(h.last_event) : 'none']].forEach(function (c) { health.appendChild(card(c[0], c[1])); });
    var detail = [];
    Object.keys(h.reasons).forEach(function (k) { detail.push(['Rejected: ' + k, fmt(h.reasons[k])]); });
    Object.keys(h.versions).forEach(function (k) { detail.push(['Client v' + k, fmt(h.versions[k])]); });
    if (detail.length) table($('bt-health-detail'), ['Detail', 'Count'], detail);
    else nothing($('bt-health-detail'), 'No rejection and no client version recorded.');
  }

  var INTEGRITY = { clean: 'Clean', cheat: 'Cheats Used', editor: 'Editor Used', both: 'Cheats & Editor Used', unknown: 'Unknown' };

  function integrity(summary, history) {
    var live = $('integrity-live');
    var range = $('d-integrity');
    clear(live);
    clear(range);
    ordered(summary.live.integrity || [], INTEGRITY).forEach(function (i) {
      live.appendChild(card(INTEGRITY[i.value] + ' now', fmt(i.count)));
    });
    $('integrity-note').textContent = 'Players online now by the character integrity their client last reported for the characters ' +
      'it plays (an older client: its whole save at sign-in). Clean: no gameplay cheats or Editor changes were recorded for ' +
      'those characters. The other states: they were. Unknown: the client reported nothing (an older version), which is never ' +
      'treated as clean. ' + (summary.clean_online_required
      ? 'Clean online is required: only Clean players may create or join a room; signing in is always accepted.'
      : 'Clean online is not required: every state is accepted and only observed.') +
      ' This is a signal from official clients, not anti-cheat; nothing here names a player.';
    rows(range, 'Sessions · last ' + history.days + ' days', ordered(history.dimensions.integrity || [], INTEGRITY),
      function (v) { return INTEGRITY[v]; });
  }

  function comms(data) {
    var totals = $('comms-totals');
    var note = $('comms-note');
    clear(totals);
    clear($('comms-table'));
    if (!data) {
      note.textContent = 'The service has not reported Comms Wheel yet.';
      return;
    }
    var total = data.messages.reduce(function (a, m) { return a + m.uses; }, 0);
    var pct = function (uses) { return (total ? 100 * uses / total : 0).toFixed(1) + '%'; };
    var rows = data.messages.slice().sort(function (a, b) { return b.uses - a.uses || a.id - b.id; });
    totals.appendChild(card('Total Uses', fmt(total)));
    totals.appendChild(card('Most Used', total ? rows[0].name + ' · ' + fmt(rows[0].uses) + ' uses · ' + pct(rows[0].uses) : 'No data yet'));
    note.textContent = 'Messages sent with the Comms Wheel since ' + timeLabel.format(data.since) + ' (Sao Paulo), when this was first started; ' +
      'earlier use is not known. Each send is counted once, by the player who sent it. Nothing else is kept: no text, ' +
      'player, room or history. Equal counts are listed in message order.';
    table($('comms-table'), ['Phrase', 'Uses', 'Share'], rows.map(function (m) {
      return [m.name, fmt(m.uses), pct(m.uses)];
    }));
  }

  function health(history) {
    var t = history.totals;
    var abuseCounts = history.dimensions.abuse;
    var node = $('health');
    clear(node);
    node.appendChild(card('Reconnects not counted as sessions', fmt(sum(abuseCounts, ['hello_reconnect_deduped']))));
    node.appendChild(card('Incompatibility rejects', fmt(t.incompatible_rejects)));
    node.appendChild(card('Rooms that used the relay', fmt(t.rooms_relayed) + ' · ' + share(t.rooms_relayed, t.rooms_closed)));
    node.appendChild(card('Room operations refused', fmt(sum(abuseCounts, ['room_create_limited', 'room_join_limited']))));
  }

  function clientRows(clients) {
    if (Array.isArray(clients)) return { rows: clients, legacy: true };
    if (clients && Array.isArray(clients.rows)) return { rows: clients.rows, legacy: false };
    return null;
  }

  function clientsNote(clients, online) {
    if (clients === undefined || clients === null) return 'The lobby sent no clients data: its object runs code older than this page.';
    if (clients.error) return 'Unavailable: ' + clients.error;
    var view = clientRows(clients);
    if (!view) return 'The lobby sent clients data in a form this page does not know (' + typeof clients + ').';
    if (view.legacy) return 'The lobby object runs an older revision than this page: ' + view.rows.length + ' rows, without totals.';
    if (!view.rows.length) return 'No signed-in connections (format ' + clients.format + ').';
    var note = fmt(clients.connections) + ' connections · ' + fmt(clients.accounts) + ' accounts · ' + fmt(clients.online) +
      ' counted online · format ' + clients.format;
    return clients.online === online ? note : note + ' (the live figures say ' + fmt(online) + ')';
  }

  function stated(v) { return v === '' || v === null || v === undefined ? '(not stated)' : String(v); }

  function clientCells(c) {
    return [stated(c.version), stated(c.platform), stated(c.client), stated(c.online_protocol), stated(c.game), stated(c.kind),
      c.listed ? 'yes' : 'no', c.in_room ? 'yes' : 'no', Array.isArray(c.flags) && c.flags.length ? c.flags.join(', ') : '(none)',
      stated(c.connections), stated(c.accounts), stated(c.online)];
  }

  // Never throws: whatever the lobby sent, the panel shows rows or says why it cannot.
  function clientsTable(clients, online) {
    var node = $('d-clients');
    clear(node);
    try {
      $('d-clients-note').textContent = clientsNote(clients, online);
      var view = clientRows(clients);
      if (!view || !view.rows.length) return;
      table(node, ['Version', 'Platform', 'Client', 'Protocol', 'Game', 'Connection', 'Listed', 'In room', 'Hello flags',
        'Connections', 'Accounts', 'Counted online'], view.rows.map(clientCells));
    } catch (error) {
      clear(node);
      $('d-clients-note').textContent = 'This page could not draw the lobby\'s answer: ' + (error && error.message ? error.message : error);
    }
  }

  var PROJECTS = ['dragon', 'opencrown', 'other', 'unknown'];
  var PROJECT_NAMES = { dragon: 'Dragon\'s Crown Pro PC', opencrown: 'OpenCrown', other: 'Other client',
    unknown: 'Legacy or unknown client' };
  var ROOM_CLASSES = [['dragon_only', 'Dragon\'s Crown Pro PC only'], ['opencrown_only', 'OpenCrown only'],
    ['mixed', 'Mixed clients'], ['other', 'Other or unknown only']];
  var ROOM_KINDS = { normal: 'Adventure', story: 'Early Story', boss_battle: 'Boss Battle' };
  var LIFETIME_NAMES = { under_1m: 'Under 1 minute', '1_5m': '1 to 5 minutes', '5_15m': '5 to 15 minutes',
    '15_60m': '15 to 60 minutes', over_1h: 'Over 1 hour' };

  // The projects' official icons, element by element: assets/launcher/icons/opencrown.svg and packaging/icons/app-icon.svg.
  // Fixed here and never read from a client; a test compares them with the files.
  var PROJECT_ART = {
    dragon: { box: '0 0 32 32', nodes: [
      ['g', { transform: 'matrix(1,0,0,1,-288,-336)' },
        [['g', { transform: 'matrix(1.02211,0,0,1,-6.99591,1)' },
           [['path', { d: 'M310.933,342C312.734,342 314.302,343.257 314.733,345.044C315.385,347.753 316.341,351.726 317.044,354.648C317.555,356.77 316.305,358.919 314.237,359.473C313.369,359.705 312.459,359.949 311.635,360.17C310.039,360.598 308.403,359.633 307.967,358.006C307.967,358.005 307.967,358.004 307.967,358.003C307.65,356.82 306.598,356 305.398,356C304.675,356 303.861,356 303.138,356C301.938,356 300.886,356.82 300.569,358.003C300.569,358.004 300.569,358.005 300.569,358.006C300.133,359.633 298.497,360.598 296.901,360.17C296.04,359.939 295.085,359.684 294.183,359.442C292.161,358.9 290.913,356.83 291.348,354.74C291.949,351.853 292.772,347.901 293.341,345.168C293.725,343.321 295.321,342 297.168,342C300.942,342 307.204,342 310.933,342Z', fill: '#F2E3AA', 'fill-rule': 'evenodd' }]]],
         ['path', { d: 'M310.812,342C307.001,342 300.601,342 296.743,342C294.383,342 292.344,343.651 291.853,345.96C291.271,348.693 290.43,352.645 289.816,355.532C289.261,358.144 290.856,360.732 293.439,361.409L296.216,362.137C298.378,362.704 300.593,361.425 301.183,359.27L301.184,359.267C301.389,358.519 302.069,358 302.845,358C302.845,358 305.155,358 305.155,358C305.931,358 306.611,358.519 306.816,359.267L306.817,359.27C307.407,361.425 309.622,362.704 311.784,362.137L314.443,361.44C317.085,360.748 318.682,358.062 318.03,355.409C317.311,352.487 316.334,348.514 315.667,345.806C315.118,343.571 313.113,342 310.812,342L310.812,342ZM310.812,344C312.193,344 313.395,344.943 313.725,346.283C313.725,346.283 316.088,355.887 316.088,355.887C316.479,357.479 315.521,359.09 313.935,359.506C313.935,359.506 311.277,360.203 311.277,360.203C310.175,360.491 309.046,359.84 308.746,358.742C308.746,358.742 308.745,358.739 308.745,358.739C308.302,357.121 306.832,356 305.155,356L302.845,356C301.168,356 299.698,357.121 299.255,358.739C299.255,358.739 299.254,358.742 299.254,358.742C298.954,359.84 297.825,360.491 296.723,360.203C296.723,360.203 293.946,359.475 293.946,359.475C292.396,359.068 291.439,357.516 291.772,355.948C292.387,353.062 293.228,349.109 293.809,346.376C294.104,344.99 295.327,344 296.743,344L310.812,344ZM297,349L296,349C295.735,349 295.48,349.105 295.293,349.293C295.105,349.48 295,349.735 295,350C295,350.265 295.105,350.52 295.293,350.707C295.48,350.895 295.735,351 296,351L297,351L297,352C297,352.265 297.105,352.52 297.293,352.707C297.48,352.895 297.735,353 298,353C298.265,353 298.52,352.895 298.707,352.707C298.895,352.52 299,352.265 299,352L299,351L300,351C300.265,351 300.52,350.895 300.707,350.707C300.895,350.52 301,350.265 301,350C301,349.735 300.895,349.48 300.707,349.293C300.52,349.105 300.265,349 300,349L299,349L299,348C299,347.735 298.895,347.48 298.707,347.293C298.52,347.105 298.265,347 298,347C297.735,347 297.48,347.105 297.293,347.293C297.105,347.48 297,347.735 297,348L297,349ZM310,351C310.552,351 311,351.448 311,352C311,352.552 310.552,353 310,353C309.448,353 309,352.552 309,352C309,351.448 309.448,351 310,351ZM308,349C308.552,349 309,349.448 309,350C309,350.552 308.552,351 308,351C307.448,351 307,350.552 307,350C307,349.448 307.448,349 308,349ZM312,349C312.552,349 313,349.448 313,350C313,350.552 312.552,351 312,351C311.448,351 311,350.552 311,350C311,349.448 311.448,349 312,349ZM310,347C310.552,347 311,347.448 311,348C311,348.552 310.552,349 310,349C309.448,349 309,348.552 309,348C309,347.448 309.448,347 310,347Z', fill: '#E0BB32', 'fill-rule': 'evenodd' }]]]] },
    opencrown: { box: '0 0 256 256', nodes: [
      ['rect', { x: '8', y: '8', width: '240', height: '240', rx: '44', fill: '#1d1a24' }],
      ['path', { d: 'M48 176 L40 84 L92 124 L128 64 L164 124 L216 84 L208 176 Z', fill: '#e2b34a', stroke: '#8a6420', 'stroke-width': '6', 'stroke-linejoin': 'round' }],
      ['rect', { x: '48', y: '176', width: '160', height: '28', rx: '6', fill: '#c9962f', stroke: '#8a6420', 'stroke-width': '6' }],
      ['circle', { cx: '40', cy: '84', r: '11', fill: '#e2b34a', stroke: '#8a6420', 'stroke-width': '5' }],
      ['circle', { cx: '128', cy: '62', r: '12', fill: '#e2b34a', stroke: '#8a6420', 'stroke-width': '5' }],
      ['circle', { cx: '216', cy: '84', r: '11', fill: '#e2b34a', stroke: '#8a6420', 'stroke-width': '5' }],
      ['circle', { cx: '128', cy: '146', r: '14', fill: '#b4304a' }],
      ['circle', { cx: '84', cy: '156', r: '9', fill: '#3a7bd5' }],
      ['circle', { cx: '172', cy: '156', r: '9', fill: '#3a7bd5' }]] }
  };
  function artNode(spec) {
    var node = svg(spec[0], spec[1]);
    (spec[2] || []).forEach(function (child) { node.appendChild(artNode(child)); });
    return node;
  }

  // The project's official icon beside its name; other and legacy clients share a neutral circle with a question mark, so
  // no figure depends on colour alone.
  function projectIcon(id) {
    if (Object.prototype.hasOwnProperty.call(PROJECT_ART, id)) {
      var art = svg('svg', { viewBox: PROJECT_ART[id].box, width: '16', height: '16', 'aria-hidden': 'true', 'class': 'project-art' });
      PROJECT_ART[id].nodes.forEach(function (spec) { art.appendChild(artNode(spec)); });
      return art;
    }
    var icon = svg('svg', { viewBox: '0 0 16 16', width: '16', height: '16', 'aria-hidden': 'true', 'class': 'project-icon' });
    icon.appendChild(svg('circle', { cx: '8', cy: '8', r: '6' }));
    icon.appendChild(svg('path', { d: 'M8 11.5h.01M6.5 6.5a1.5 1.5 0 1 1 2 1.4c-.4.2-.5.5-.5.9' }));
    return icon;
  }
  function projectName(id) { return Object.prototype.hasOwnProperty.call(PROJECT_NAMES, id) ? PROJECT_NAMES[id] : String(id); }
  function projectCell(id) {
    var td = el('td');
    var label = el('span', 'project');
    label.appendChild(projectIcon(id));
    label.appendChild(el('span', '', projectName(id)));
    td.appendChild(label);
    return td;
  }
  function projectsCell(ids) {
    var td = el('td');
    ids.forEach(function (id, i) {
      if (i) td.appendChild(document.createTextNode(' + '));
      var label = el('span', 'project');
      label.appendChild(projectIcon(id));
      label.appendChild(el('span', '', projectName(id)));
      td.appendChild(label);
    });
    if (!ids.length) td.textContent = '–';
    return td;
  }
  function listText(items) {
    return Array.isArray(items) && items.length ? items.map(function (i) { return i.value + ' ' + fmt(i.count); }).join(' · ') : '–';
  }
  function kindCount(kinds, name) {
    var found = (kinds || []).filter(function (k) { return k.value === name; })[0];
    return found ? found.count : 0;
  }
  // "project|value" rows of a history dimension; an overflow row ("Other") has no project.
  function byProject(rows) {
    var out = {};
    (rows || []).forEach(function (r) {
      var cut = r.value.indexOf('|');
      var project = cut < 0 ? '' : r.value.slice(0, cut);
      var value = cut < 0 ? r.value : r.value.slice(cut + 1);
      (out[project] = out[project] || []).push({ value: value, count: r.count });
    });
    return out;
  }
  function countOf(rows, value) {
    var found = (rows || []).filter(function (r) { return r.value === value; })[0];
    return found ? found.count : 0;
  }

  function sharedOnline(data, history) {
    var cards = $('so-cards');
    clear(cards);
    ['so-projects', 'so-classes', 'so-hosts', 'so-active'].forEach(function (id) { clear($(id)); });
    if (!data) { $('so-note').textContent = 'The lobby sent no Shared Online data: its object runs code older than this page.'; return; }
    if (data.error) { $('so-note').textContent = 'Unavailable: ' + data.error; return; }
    $('so-note').textContent = 'Each client is what its own hello named; a name is self-reported, never proof. Builds that name ' +
      'no client (every release before this field) are listed as legacy or unknown. Counted since ' + timeLabel.format(data.since) +
      ' (Sao Paulo); nothing before that is attributed.';
    data.projects.forEach(function (p) { cards.appendChild(card(projectName(p.id) + ' online', fmt(p.online))); });
    var head = ['Client', 'Online', 'Accounts', 'Connections', 'Game', 'Launcher', 'Background', 'Platforms (online)', 'Versions (online)'];
    table($('so-projects'), head, data.projects.map(function (p) {
      return [projectCell(p.id), fmt(p.online), fmt(p.accounts), fmt(p.connections), fmt(kindCount(p.kinds, 'game')),
        fmt(kindCount(p.kinds, 'launcher')), fmt(kindCount(p.kinds, 'background')), listText(p.platforms),
        listText((p.versions || []).map(function (v) { return { value: /^[0-9]/.test(v.value) ? 'v' + v.value : v.value, count: v.count }; }))];
    }));
    table($('so-classes'), ['Composition', 'Rooms'], ROOM_CLASSES.map(function (c) { return [c[1], fmt(data.rooms.classes[c[0]])]; }));
    table($('so-hosts'), ['Host client', 'Rooms'], data.rooms.hosts.map(function (h) { return [projectCell(h.value), fmt(h.count)]; }));
    table($('so-active'), ['Age', 'Players', 'Connected', 'Composition', 'Host client', 'Clients', 'Platforms', 'Room', 'Relay'],
      data.rooms.shown.map(function (r) {
        var cls = ROOM_CLASSES.filter(function (c) { return c[0] === r.class; })[0];
        return [Math.round(r.age_ms / 60000) + ' min', r.members + ' / ' + r.slots, fmt(r.connected), cls ? cls[1] : String(r.class),
          projectCell(r.host_project), projectsCell(r.projects), r.platforms.join(', ') || '–', ROOM_KINDS[r.kind] || String(r.kind),
          r.relayed ? 'used' : 'no'];
      }));
    sharedHistory(history);
  }

  function sharedHistory(history) {
    ['so-h-projects', 'so-h-daily', 'so-h-rooms', 'so-h-joins', 'so-h-lifetime', 'so-h-party', 'so-h-mix', 'so-h-versions']
      .forEach(function (id) { clear($(id)); });
    var shared = history.shared_online;
    if (!shared || shared.error) {
      $('so-history-note').textContent = shared ? 'Unavailable: ' + shared.error : 'The lobby sent no Shared Online history.';
      return;
    }
    var d = history.dimensions;
    $('so-history-note').textContent = history.first + ' to ' + history.last + '. Unique accounts are kept ' +
      '90 days, as salted digests. Rooms are attributed only when created after ' + timeLabel.format(shared.since) + '.';
    var connections = byProject(d.client_connection);
    var traffic = byProject(d.client_traffic);
    var unique = {};
    (shared.unique || []).forEach(function (u) { unique[u.project] = u.accounts; });
    var peak = {};
    (shared.peaks || []).forEach(function (p) { peak[p.project] = Math.max(peak[p.project] || 0, p.peak); });
    var parties = {};
    (d.party_report_project || []).forEach(function (r) { parties[r.value] = r.count; });
    table($('so-h-projects'), ['Client', 'Sessions', 'Unique accounts', 'Highest peak', 'Rooms hosted', 'Connections',
      'Lobby messages', 'Relay frames', 'Relay MiB', 'Party reports'], PROJECTS.map(function (id) {
      var t = traffic[id] || [];
      return [projectCell(id), fmt(countOf(d.client_session, id)), fmt(unique[id]), fmt(peak[id]),
        fmt(countOf(d.room_host_project, id)), fmt((connections[id] || []).reduce(function (a, r) { return a + r.count; }, 0)),
        fmt(countOf(t, 'text')), fmt(countOf(t, 'relay')), (countOf(t, 'relay_bytes') / 1048576).toFixed(1), fmt(parties[id])];
    }));
    var days = {};
    (shared.accounts || []).forEach(function (r) { (days[r.day] = days[r.day] || {})[r.project] = r.accounts; });
    var peaks = {};
    (shared.peaks || []).forEach(function (r) { (peaks[r.day] = peaks[r.day] || {})[r.project] = r.peak; });
    var dayHead = ['Day'];
    PROJECTS.forEach(function (id) { dayHead.push(projectName(id) + ' accounts', projectName(id) + ' peak'); });
    table($('so-h-daily'), dayHead, Object.keys(days).concat(Object.keys(peaks)).filter(function (day, i, all) {
      return all.indexOf(day) === i;
    }).sort().map(function (day) {
      var row = [day];
      PROJECTS.forEach(function (id) { row.push(fmt((days[day] || {})[id]), fmt((peaks[day] || {})[id])); });
      return row;
    }));
    var relayed = {};
    (d.room_projects_relayed || []).forEach(function (r) { relayed[r.value] = r.count; });
    table($('so-h-rooms'), ['Clients', 'Rooms', 'Used the relay'], (d.room_projects || []).map(function (r) {
      return [projectsCell(r.value === 'Other' ? [] : r.value.split('+')), fmt(r.count), fmt(relayed[r.value])];
    }));
    table($('so-h-joins'), ['Host client', 'Joining client', 'Joins', 'Across projects'], (d.join_projects || []).map(function (r) {
      var pair = r.value.split('>');
      return [projectCell(pair[0]), projectCell(pair[1] || ''), fmt(r.count), pair[0] !== pair[1] ? 'yes' : 'no'];
    }));
    table($('so-h-lifetime'), ['Duration', 'Mixed rooms'], (d.mixed_room_lifetime || []).map(function (r) {
      return [LIFETIME_NAMES[r.value] || r.value, fmt(r.count)];
    }));
    table($('so-h-party'), ['Room composition', 'Party reports'], (d.party_report_room || []).map(function (r) {
      var cls = ROOM_CLASSES.filter(function (c) { return c[0] === r.value; })[0];
      return [cls ? cls[1] : r.value, fmt(r.count)];
    }));
    table($('so-h-mix'), ['Clients and platforms in rooms with a guest', 'Rooms'], (d.project_platform_mix || []).map(function (r) {
      return [r.value.split('+').map(function (pair) {
        var cut = pair.indexOf(':');
        return cut < 0 ? pair : projectName(pair.slice(0, cut)) + ' on ' + pair.slice(cut + 1);
      }).join(' + '), fmt(r.count)];
    }));
    var versions = [];
    [['client_version', 'Version'], ['client_platform', 'Platform']].forEach(function (dim) {
      var grouped = byProject(d[dim[0]]);
      Object.keys(grouped).forEach(function (id) {
        grouped[id].forEach(function (r) { versions.push([dim[1], id ? projectCell(id) : 'Over the daily bound', r.value, fmt(r.count)]); });
      });
    });
    table($('so-h-versions'), ['Kind', 'Client', 'Value', 'Sessions'], versions);
  }

  function dailyTable(daily) {
    var table = $('daily');
    clear(table);
    var cols = [['day', 'Day'], ['sessions', 'Sessions'], ['peak_online', 'Peak online'], ['peak_in_rooms', 'Peak in rooms'],
      ['peak_rooms', 'Peak rooms'], ['rooms_created', 'Rooms created'], ['room_joins', 'Joins'], ['rooms_with_guest', 'With guest'],
      ['rooms_relayed', 'Relay rooms'], ['incompatible_rejects', 'Rejects']];
    var head = el('tr');
    cols.forEach(function (c) { head.appendChild(el('th', '', c[1])); });
    var thead = el('thead');
    thead.appendChild(head);
    table.appendChild(thead);
    var body = el('tbody');
    daily.slice().reverse().forEach(function (d) {
      var tr = el('tr');
      cols.forEach(function (c) { tr.appendChild(el('td', '', c[0] === 'day' ? d.day : fmt(d[c[0]]))); });
      body.appendChild(tr);
    });
    table.appendChild(body);
  }

  function rejects(history) {
    var node = $('rejects');
    clear(node);
    var total = history.daily.reduce(function (a, d) { return a + d.incompatible_rejects; }, 0);
    node.appendChild(el('p', 'muted', fmt(total) + ' operations refused for an incompatible protocol in the last ' + history.days +
      ' days. Rooms only hidden from a search are not counted.'));
    rows(node, 'By reason', history.dimensions.reject, function (v) { return REJECTS[v] || v; });
  }

  function abuse(history) {
    var node = $('abuse');
    clear(node);
    var items = history.dimensions.abuse;
    node.appendChild(el('p', 'muted', 'Counts over the last ' + history.days + ' days, written about every 15 minutes.'));
    if (!items.length) node.appendChild(el('p', 'empty', 'None'));
    var table = el('table');
    var body = el('tbody');
    items.forEach(function (item) {
      var tr = el('tr');
      tr.appendChild(el('td', '', ABUSE[item.value] || item.value));
      tr.appendChild(el('td', '', fmt(item.count)));
      body.appendChild(tr);
    });
    table.appendChild(body);
    node.appendChild(table);
  }

  var bugReports = [];
  var bugTicket = '';
  var bugLoadingTicket = '';
  var bugLogText = '';
  var view = 'dashboard';
  var stampLabel = new Intl.DateTimeFormat('en-GB', { timeZone: ZONE, day: 'numeric', month: 'short', year: 'numeric', hour: '2-digit', minute: '2-digit' });
  var bugDayLabel = new Intl.DateTimeFormat('en-CA', { timeZone: ZONE, year: 'numeric', month: '2-digit', day: '2-digit' });
  var BUG_STATUSES = {
    new: ['New', 'The report has not been reviewed yet.'],
    investigating: ['Investigating', 'The report is being investigated.'],
    awaiting_player_test: ['Awaiting player test', 'The player is asked in the launcher whether this fixed the issue. The message below is what they see, and saving a change asks again.'],
    fixed: ['Fixed', 'The problem has been corrected.'],
    cannot_reproduce: ['Cannot reproduce', 'The problem could not be reproduced with the available information.'],
    duplicate: ['Duplicate', 'The same problem is already tracked by another report.'],
    not_a_bug: ['Not a bug', 'The reported behavior is expected or is not a Dragon\u2019s Crown Pro bug.'],
    closed: ['Closed', 'The report was intentionally finished without a specific fix or another more precise status. It does not mean Fixed.']
  };

  function bugOptions(id, key) {
    var select = $(id);
    var chosen = select.value;
    var seen = {};
    bugReports.forEach(function (r) { seen[r[key]] = true; });
    clear(select);
    var all = el('option', '', 'All');
    all.value = '';
    select.appendChild(all);
    Object.keys(seen).sort().forEach(function (value) {
      var option = el('option', '', value);
      option.value = value;
      select.appendChild(option);
    });
    select.value = seen[chosen] ? chosen : '';
  }

  function bugShown() {
    var version = $('bug-version').value;
    var build = $('bug-build').value;
    var day = $('bug-day').value;
    var status = $('bug-status-filter').value;
    var feedback = $('bug-feedback-filter').value;
    return bugReports.filter(function (r) {
      return (!version || r.launcher_version === version) && (!build || r.game_build === build) &&
        (!day || bugDayLabel.format(r.ms) === day) && (!status || r.status === status) && (!feedback || r.player_feedback === feedback);
    });
  }

  function showNewCount() {
    var count = bugReports.filter(function (r) { return r.status === 'new'; }).length;
    var badge = $('bug-new-count');
    badge.textContent = fmt(count);
    badge.className = count > 0 ? 'tab-count active' : 'tab-count';
    badge.title = count + ' ' + (count === 1 ? 'report' : 'reports') + ' with status New';
  }

  var FEEDBACK_LABELS = { pending: 'Awaiting response', fixed: 'Player confirmed fixed', not_fixed: 'Still happening' };

  function feedbackBadge(feedback) {
    return FEEDBACK_LABELS[feedback] ? el('span', 'feedback-badge ' + feedback, FEEDBACK_LABELS[feedback]) : null;
  }

  function bugFeedbackFacts(r) {
    var label = FEEDBACK_LABELS[r.player_feedback];
    var list = $('bug-feedback-facts');
    clear(list);
    $('bug-feedback').hidden = !label;
    $('bug-feedback-state').textContent = label || '';
    if (!label || r.player_feedback === 'pending') return;
    bugFact(list, 'Response time', stampLabel.format(r.player_feedback_at) + ' (Sao Paulo)');
    bugFact(list, 'Launcher version', r.player_feedback_launcher_version);
    bugFact(list, 'Game build', r.player_feedback_game_build);
  }

  function bugFact(list, name, value) {
    list.appendChild(el('dt', '', name));
    list.appendChild(el('dd', '', value || '–'));
  }

  function showBugStatusMeaning() {
    var status = $('bug-status').value;
    $('bug-status-meaning').textContent = BUG_STATUSES[status][1];
    $('bug-fixed-field').hidden = status !== 'fixed';
  }

  function bugStatusForm(r) {
    $('bug-status').value = r.status;
    $('bug-fixed').value = r.fixed_version;
    $('bug-message').value = r.player_message;
    $('bug-status-note').textContent = '';
    showBugStatusMeaning();
    bugFeedbackFacts(r);
  }

  // An Android log ends with the system's record of how the game ended ("[outcome]" lines): a crash recorded there
  // comes with no separate crash file.
  function logCrash(text) {
    var crash = { result: '', signal: '', thread: '', frames: [] };
    String(text || '').split('\n').forEach(function (line) {
      var at = line.indexOf('[outcome] ');
      if (at < 0) return;
      var body = line.slice(at + 10);
      if (body.indexOf('result: ') === 0) crash.result = body.slice(8);
      else if (body.indexOf('crash: ') === 0) crash.signal = body.slice(7);
      else if (body.indexOf('crash thread: ') === 0) crash.thread = body.slice(14);
      else if (/^\s+#\d+ /.test(body) && crash.frames.length < 32) crash.frames.push(body.trim());
    });
    return crash.signal || /crash|not responding/i.test(crash.result) ? crash : null;
  }

  function bugDumpLabel(r) {
    if (r.dump_status === 'stored') return 'Stored, ' + r.dump_file + ' (' + fmt(r.dump_bytes) + ' bytes)';
    if (r.dump_status === 'uploading') return 'Announced, upload not finished (' + r.dump_file + ')';
    return logCrash(r.log_text) ? 'No separate crash file; the log records the crash' : 'No crash report';
  }

  function bugCrashFacts(facts, r) {
    var crash = logCrash(r.log_text);
    if (!crash) return;
    bugFact(facts, 'Crash category', crash.result);
    bugFact(facts, 'Signal', crash.signal);
    bugFact(facts, 'Crash thread', crash.thread);
    facts.appendChild(el('dt', '', 'Backtrace'));
    var trace = el('dd', 'bug-backtrace', '');
    trace.appendChild(el('pre', '', crash.frames.length ? crash.frames.join('\n') : '–'));
    facts.appendChild(trace);
  }

  function bugDetail(r) {
    bugTicket = r.ticket;
    bugLoadingTicket = '';
    bugLogText = r.log_text;
    $('bug-title').textContent = r.ticket;
    $('bug-text').textContent = r.description;
    var facts = $('bug-facts');
    clear(facts);
    bugFact(facts, 'Report ID', r.ticket);
    bugFact(facts, 'Submitted', stampLabel.format(r.ms) + ' (Sao Paulo)');
    bugFact(facts, 'Launcher version', r.launcher_version);
    bugFact(facts, 'Game build', r.game_build);
    bugFact(facts, 'Game version', r.game_version);
    bugFact(facts, 'CUSA', r.cusa);
    bugFact(facts, 'Operating system', r.operating_system);
    bugFact(facts, 'Original log file', r.log_file);
    bugFact(facts, 'Log clipped', r.log_clipped === 'yes' ? 'Yes, only its end was sent' : 'No');
    bugFact(facts, 'Crash report', bugDumpLabel(r));
    bugCrashFacts(facts, r);
    $('bug-download-dump').hidden = r.dump_status !== 'stored';
    $('bug-log-name').textContent = 'Sanitized log';
    $('bug-log').textContent = bugLogText;
    $('bug-note').textContent = '';
    bugStatusForm(r);
    $('bug-detail').hidden = false;
    renderBugList();
  }

  function openBugReport(ticket) {
    bugLoadingTicket = ticket;
    return api('/admin/api/incidents/' + encodeURIComponent(ticket)).then(function (report) {
      if (report.ticket === bugLoadingTicket) bugDetail(report);
    }).catch(function (error) {
      if (error instanceof AuthError) { signOut('The token was not accepted.'); return; }
      if (ticket !== bugLoadingTicket) return;
      bugLoadingTicket = '';
      $('bug-count').textContent = 'Could not open ' + ticket + '.';
    });
  }

  function forgetBugReport() {
    bugTicket = '';
    bugLoadingTicket = '';
    bugLogText = '';
    $('bug-detail').hidden = true;
  }

  function closeBugReport() {
    forgetBugReport();
    renderBugList();
  }

  function toggleBugReport(ticket) {
    if (ticket === bugTicket) closeBugReport();
    else openBugReport(ticket);
  }

  function downloadBugLog() {
    return downloadBugFile('log', '.log', 'the log');
  }

  function downloadBugDump() {
    return downloadBugFile('dump', '.dmp', 'the minidump');
  }

  function downloadBugFile(path, extension, what) {
    var ticket = bugTicket;
    if (!ticket) return Promise.resolve();
    return request('/admin/api/incidents/' + encodeURIComponent(ticket) + '/' + path).then(function (r) {
      var named = /filename="([^"]+)"/.exec(r.headers.get('Content-Disposition') || '');
      return r.blob().then(function (blob) {
        var url = URL.createObjectURL(blob);
        var link = el('a');
        link.href = url;
        link.download = named ? named[1] : ticket + extension;
        link.click();
        setTimeout(function () { URL.revokeObjectURL(url); }, 1000);
      });
    }).catch(function (error) {
      if (error instanceof AuthError) { signOut('The token was not accepted.'); return; }
      $('bug-note').textContent = 'Could not download ' + what + '.';
    });
  }

  function copyBugLog() {
    if (!bugLogText) return Promise.resolve();
    var say = function (text) { $('bug-note').textContent = text; };
    if (!navigator.clipboard || !navigator.clipboard.writeText) { say('Copying is not available in this browser.'); return Promise.resolve(); }
    return navigator.clipboard.writeText(bugLogText).then(function () { say('Log copied.'); }, function () { say('Could not copy the log.'); });
  }

  function saveBugStatus() {
    var ticket = bugTicket;
    if (!ticket) return Promise.resolve();
    var status = $('bug-status').value;
    var change = { status: status, fixed_version: status === 'fixed' ? $('bug-fixed').value.trim() : '', player_message: $('bug-message').value };
    return request('/admin/api/incidents/' + encodeURIComponent(ticket) + '/status', JSON.stringify(change)).then(function (r) {
      return r.json();
    }).then(function (saved) {
      bugReports.forEach(function (r) {
        if (r.ticket === ticket) { r.status = saved.status; r.status_updated_at = saved.status_updated_at; r.player_feedback = saved.player_feedback; }
      });
      renderBugList();
      if (ticket !== bugTicket) return;
      bugStatusForm(saved);
      $('bug-status-note').textContent = 'Saved.';
    }).catch(function (error) {
      if (error instanceof AuthError) { signOut('The token was not accepted.'); return; }
      if (ticket === bugTicket) $('bug-status-note').textContent = 'Could not save the status. Check the version and the message.';
    });
  }

  var BUG_COLUMNS = ['Report ID', 'Status', 'Player feedback', 'Submitted', 'Launcher', 'Game build', 'Operating system', 'Description'];
  var BUG_COLUMN_CLASSES = ['col-id', 'col-status', 'col-feedback', 'col-submitted', 'col-launcher', 'col-build', 'col-os', ''];

  function removeBugReport(ticket) {
    bugReports = bugReports.filter(function (r) { return r.ticket !== ticket; });
    if (bugTicket === ticket || bugLoadingTicket === ticket) forgetBugReport();
    bugOptions('bug-version', 'launcher_version');
    bugOptions('bug-build', 'game_build');
    renderBugList();
    $('bug-count').textContent = ticket + ' deleted. ' + $('bug-count').textContent;
  }

  function setDeleteBusy(busy) {
    deleting = busy;
    $('delete-cancel').disabled = busy;
    $('delete-confirm').disabled = busy;
  }

  function openDelete() {
    if (!bugTicket) return;
    deleteTicket = bugTicket;
    $('delete-title').textContent = 'Delete ' + deleteTicket + ' permanently?';
    $('delete-error').textContent = '';
    setDeleteBusy(false);
    $('delete-backdrop').hidden = false;
    $('delete-cancel').focus();
  }

  function closeDelete() {
    if (deleting) return;
    deleteTicket = '';
    $('delete-backdrop').hidden = true;
  }

  function confirmDelete() {
    var ticket = deleteTicket;
    if (!ticket || deleting) return Promise.resolve();
    setDeleteBusy(true);
    var finish = function () {
      setDeleteBusy(false);
      deleteTicket = '';
      $('delete-backdrop').hidden = true;
      removeBugReport(ticket);
    };
    return request('/admin/api/incidents/' + encodeURIComponent(ticket), undefined, 'DELETE').then(finish, function (error) {
      if (error instanceof AuthError) { setDeleteBusy(false); signOut('The token was not accepted.'); return; }
      if (error && error.status === 404) { finish(); return; }
      setDeleteBusy(false);
      $('delete-error').textContent = 'Could not delete the report. Try again.';
    });
  }

  function bugTicketCell(r) {
    var td = el('td');
    var button = el('button', 'ticket', r.ticket);
    button.type = 'button';
    button.addEventListener('click', function () { toggleBugReport(r.ticket); });
    td.appendChild(button);
    return td;
  }

  function bugFeedbackCell(r) {
    var badge = feedbackBadge(r.player_feedback);
    if (!badge) return el('td', 'muted', '–');
    var td = el('td');
    td.appendChild(badge);
    return td;
  }

  function renderBugList() {
    var shown = bugShown();
    showNewCount();
    table($('bug-list'), BUG_COLUMNS, shown.map(function (r) {
      return [bugTicketCell(r), BUG_STATUSES[r.status][0], bugFeedbackCell(r), stampLabel.format(r.ms), r.launcher_version, r.game_build || '–',
        r.operating_system, el('td', 'bug-summary', r.preview)];
    }), function (i) { return shown[i].ticket === bugTicket ? 'selected' : ''; }, BUG_COLUMN_CLASSES);
    $('bug-count').textContent = !bugReports.length ? 'No reports yet.'
      : shown.length === bugReports.length ? fmt(shown.length) + ' reports' : fmt(shown.length) + ' of ' + fmt(bugReports.length) + ' reports';
  }

  function loadBugReports() {
    $('bug-count').textContent = 'Loading…';
    return api('/admin/api/incidents').then(function (r) {
      bugReports = r.incidents;
      bugOptions('bug-version', 'launcher_version');
      bugOptions('bug-build', 'game_build');
      renderBugList();
    }).catch(function (error) {
      if (error instanceof AuthError) { signOut('The token was not accepted.'); return; }
      $('bug-count').textContent = error && error.message ? error.message : 'Could not load the reports.';
    });
  }

  function showView(name) {
    view = name;
    if (kept) writeStored(VIEW_KEY, name === 'bugs' ? name : '');
    $('view-dashboard').hidden = name !== 'dashboard';
    $('view-bugs').hidden = name !== 'bugs';
    $('tab-dashboard').setAttribute('aria-selected', String(name === 'dashboard'));
    $('tab-bugs').setAttribute('aria-selected', String(name === 'bugs'));
  }

  function render(summary, history) {
    clientsTable(summary.clients, summary.live && summary.live.online);
    $('c-online').textContent = fmt(summary.live.online);
    $('c-in-rooms').textContent = fmt(summary.live.in_rooms);
    $('c-rooms').textContent = fmt(summary.live.rooms);
    $('c-peak').textContent = fmt(summary.today.peak_online);
    $('c-sessions').textContent = fmt(summary.today.sessions);
    $('c-rooms-today').textContent = fmt(summary.today.rooms_created);
    $('c-joins-today').textContent = fmt(summary.today.room_joins);
    comparison(history);
    activity(history);
    parties(history);
    story(summary.story);
    boss(summary.boss);
    bossTelemetry(summary.boss ? summary.boss.telemetry || null : null);
    trophies(summary.boss ? summary.boss.trophies || null : null);
    leaderboardErrors(summary.boss ? summary.boss.leaderboard_errors || null : null);
    combat(summary.boss ? summary.boss.combat || null : null);
    integrity(summary, history);
    comms(summary.comms);
    sharedOnline(summary.shared_online, history);
    health(history);
    usageChart($('usage'), history);
    barChart($('h-sessions'), history.daily, 'sessions', 'Sessions');
    barChart($('h-rooms'), history.daily, 'rooms_created', 'Rooms created');
    barChart($('h-joins'), history.daily, 'room_joins', 'Successful joins');
    barChart($('h-peak-online'), history.daily, 'peak_online', 'Peak online');
    barChart($('h-peak-rooms'), history.daily, 'peak_in_rooms', 'Peak in rooms');
    distribution('d-platform', summary.live.platform, history.dimensions.platform, history.days);
    distribution('d-version', summary.live.version, history.dimensions.version, history.days,
      function (v) { return /^[0-9]/.test(v) ? 'v' + v : v; });
    distribution('d-country', summary.live.country, history.dimensions.country, history.days, countryText);
    dailyTable(history.daily);
    rejects(history);
    abuse(history);
    $('status').textContent = 'Updated ' + timeLabel.format(summary.generated) + ' (Sao Paulo)';
  }

  var AD_FILTERS = ['version', 'android', 'gpu', 'driver', 'model'];
  var AD_TABLES = ['ad-outcomes', 'ad-models', 'ad-gpus', 'ad-drivers'];
  var AD_LISTS = [['ad-d-model', 'Devices', 'model'], ['ad-d-manufacturer', 'Manufacturers', 'manufacturer'],
    ['ad-d-android', 'Android versions', 'android'], ['ad-d-api', 'API levels', 'api'], ['ad-d-soc', 'SoCs', 'soc'],
    ['ad-d-gpu', 'GPU hardware', 'gpu'], ['ad-d-vulkan-device', 'Vulkan devices', 'vulkan_device'],
    ['ad-d-driver', 'Graphics drivers', 'driver'], ['ad-d-turnip', 'Turnip versions', 'turnip'],
    ['ad-d-vulkan', 'Vulkan versions', 'vulkan'], ['ad-d-ram', 'RAM', 'ram'], ['ad-d-duration', 'Session length', 'duration'],
    ['ad-d-crash', 'Native crash signals', 'crash'], ['ad-d-mode', 'Online or offline', 'mode']];
  var OUTCOME_NAMES = { normal: 'Normal exit', user_closed: 'Closed by the user', native_crash: 'Native crash',
    java_crash: 'Java crash', anr: 'Not responding (ANR)', freeze: 'Freeze detected', graphics_failed: 'Graphics failed to start',
    low_memory: 'Ended for low memory', killed: 'Unexpected termination', unknown: 'Unknown' };
  var AD_VALUE_NAMES = {
    ram: { under_3_gb: 'Under 3 GB', '3_4_gb': '3 to 4 GB', '4_6_gb': '4 to 6 GB', '6_8_gb': '6 to 8 GB', '8_12_gb': '8 to 12 GB',
      '12_gb_or_more': '12 GB or more' },
    duration: { under_1m: 'Under 1 minute', '1_5m': '1 to 5 minutes', '5_15m': '5 to 15 minutes', '15_60m': '15 to 60 minutes',
      over_1h: 'Over 1 hour' },
    driver: { turnip: 'Turnip', system: 'System' },
    outcome: OUTCOME_NAMES,
    mode: { online: 'Online', offline: 'Offline' }
  };

  function adName(list, value) {
    if (value === 'unavailable') return 'Unavailable';
    var names = AD_VALUE_NAMES[list];
    return names && names[value] ? names[value] : value;
  }
  function adMs(v) { return v === null || v === undefined ? '–' : v > 1000 ? 'over 1000 ms' : v + ' ms'; }
  function adMib(v) { return v === null || v === undefined ? '–' : fmt(v) + ' MiB'; }
  function adNumber(v) { return v === null || v === undefined ? '–' : String(v); }
  // A share of the runs, or the plain count while there are too few runs for a percentage.
  function adShare(count, runs, min) {
    return runs >= min ? ratio(count / runs) + ' of runs' : fmt(count) + ' of ' + fmt(runs) + ' runs';
  }
  function adCoverage(n, runs, min) {
    if (n === null || n === undefined) return '';
    return fmt(n) + ' of ' + fmt(runs) + ' runs' + (n < min ? ' · needs ' + fmt(min) : '');
  }
  function adSample(n, min) { return fmt(n) + (n < min ? ' (too few)' : ''); }

  function androidQuery() {
    var parts = ['days=' + encodeURIComponent($('ad-days').value || '30')];
    AD_FILTERS.forEach(function (name) {
      var value = $('ad-' + name).value;
      if (value) parts.push(name + '=' + encodeURIComponent(value));
    });
    return parts.join('&');
  }

  function fillAndroidFilter(name, options, chosen) {
    var select = $('ad-' + name);
    clear(select);
    var all = el('option', '', 'All');
    all.value = '';
    select.appendChild(all);
    var values = options.map(function (o) { return o.value; });
    if (chosen && values.indexOf(chosen) < 0) values.unshift(chosen);
    values.forEach(function (v) {
      var option = el('option', '', v);
      option.value = v;
      select.appendChild(option);
    });
    select.value = chosen || '';
  }

  function androidGroups(node, first, groups, min) {
    if (!groups.length) { nothing(node, 'No run in this selection.'); return; }
    table(node, [first, 'Runs', 'Crash Rate', 'Abnormal Rate', 'Average FPS', 'Frame Time p50', 'Frame Time p95', 'Frame Time p99',
      'Severe Stalls / Hour', 'Average Peak RSS', 'Average PSS', 'Performance Sample'], groups.map(function (g) {
      return [adName('', g.value), fmt(g.runs), ratio(g.crash_rate), ratio(g.abnormal_rate), adNumber(g.fps), adMs(g.p50_ms),
        adMs(g.p95_ms), adMs(g.p99_ms), adNumber(g.severe_stalls_per_hour), adMib(g.rss_peak_mib), adMib(g.pss_avg_mib),
        adSample(g.sample, min)];
    }));
  }

  function androidDevices(data) {
    var cards = $('ad-cards');
    var health = $('ad-health');
    clear(cards);
    clear(health);
    AD_LISTS.forEach(function (l) { clear($(l[0])); });
    if (!data || !data.totals) {
      $('ad-note').textContent = 'The service has not reported Android device diagnostics: an older Worker, or the read failed.';
      $('ad-sample-note').textContent = '';
      $('ad-health-note').textContent = '';
      AD_TABLES.forEach(function (id) { clear($(id)); });
      return;
    }
    var min = data.min_sample;
    var t = data.totals;
    AD_FILTERS.forEach(function (name) { fillAndroidFilter(name, data.options[name] || [], data.filters[name] || ''); });
    $('ad-note').textContent = 'Game runs reported by Android players who turned on Share Device Diagnostics, one report per ' +
      'finished run, recorded from ' + timeLabel.format(data.since) + ' (Sao Paulo); nothing before that exists. ' +
      'Last ' + data.days + ' days from ' + data.first + '. Averages, percentiles and rates are withheld (–) for fewer than ' +
      min + ' runs. A crash is a native crash, a Java crash or an ANR; abnormal is any end but a normal exit or the user closing the game.';
    [['Android Runs', fmt(t.runs), data.days === 1 ? 'last 24 hours' : 'last ' + data.days + ' days'],
      ['Normal Exits', fmt(t.normal), adShare(t.normal, t.runs, min)],
      ['Abnormal Exits', fmt(t.abnormal), adShare(t.abnormal, t.runs, min)],
      ['Crash Rate', ratio(t.crash_rate), fmt(t.crashes) + ' of ' + fmt(t.runs) + ' runs'],
      ['Graphics Failed to Start', fmt(t.graphics_failures), adShare(t.graphics_failures, t.runs, min)],
      ['Freezes Detected', fmt(t.outcomes.freeze), adShare(t.outcomes.freeze, t.runs, min)],
      ['Average FPS', t.fps === null ? '–' : t.fps + ' FPS', adCoverage(t.sample, t.runs, min)],
      ['Frame Time p95', adMs(t.p95_ms), adCoverage(t.frame_sample, t.runs, min)],
      ['Severe Stalls / Hour', adNumber(t.severe_stalls_per_hour), adCoverage(t.frame_sample, t.runs, min)],
      ['Average Peak RSS', adMib(t.rss_peak_mib), adCoverage(t.rss_sample, t.runs, min)],
      ['Average PSS', adMib(t.pss_avg_mib), adCoverage(t.pss_sample, t.runs, min)],
      ['Memory Pressure / Run', adNumber(t.memory_pressure_per_run), adCoverage(t.pressure_sample, t.runs, min)],
      ['Average Session', t.average_duration_s === null ? '–' : fmt(Math.round(t.average_duration_s / 60)) + ' min',
        adCoverage(t.runs, t.runs, min)],
      ['Online Runs', fmt(t.online_runs), adShare(t.online_runs, t.runs, min)]]
      .forEach(function (c) { cards.appendChild(card(c[0], c[1], c[2])); });
    table($('ad-outcomes'), ['Outcome', 'Runs', 'Share'], Object.keys(OUTCOME_NAMES).map(function (k) {
      return [OUTCOME_NAMES[k], fmt(t.outcomes[k]), share(t.outcomes[k], t.runs)];
    }));
    $('ad-sample-note').textContent = 'Runs counts every report; Performance Sample counts the runs that showed frames in the ' +
      'foreground. A frame over 250 ms is a severe stall.';
    androidGroups($('ad-models'), 'Device', data.by_model, min);
    androidGroups($('ad-gpus'), 'GPU', data.by_gpu, min);
    if (data.by_driver.length) {
      table($('ad-drivers'), ['Driver', 'Runs', 'Crashes', 'Crash Rate', 'Graphics Failed to Start', 'Average FPS', 'Performance Sample'],
        data.by_driver.map(function (g) {
          return [adName('driver', g.value), fmt(g.runs), fmt(g.crashes), ratio(g.crash_rate), fmt(g.graphics_failures),
            adNumber(g.fps), adSample(g.sample, min)];
        }));
    } else nothing($('ad-drivers'), 'No run in this selection.');
    AD_LISTS.forEach(function (l) {
      rows($(l[0]), l[1], data.distributions[l[2]] || [], function (v) { return adName(l[2], v); });
    });
    var h = data.health;
    $('ad-health-note').textContent = 'Deliveries over the last ' + h.days + ' days, whatever the selection above.';
    [['Reports Received', fmt(h.received)], ['Accepted', fmt(h.accepted)], ['Duplicates Ignored', fmt(h.duplicates)],
      ['Rejected', fmt(h.rejected)]].forEach(function (c) { health.appendChild(card(c[0], c[1])); });
    Object.keys(h.reasons).forEach(function (k) { health.appendChild(card('Rejected: ' + k, fmt(h.reasons[k]))); });
  }

  function loadAndroid() {
    return api('/admin/api/android?' + androidQuery()).then(androidDevices).catch(function (error) {
      if (error instanceof AuthError) { signOut('The token was not accepted.'); return; }
      androidDevices(null);
    });
  }

  function load() {
    var days = $('range').value;
    $('status').textContent = 'Loading…';
    loadAndroid();
    return Promise.all([api('/admin/api/summary'), api('/admin/api/history?days=' + encodeURIComponent(days))])
      .then(function (r) { render(r[0], r[1]); })
      .catch(function (error) {
        if (error instanceof AuthError) { signOut('The token was not accepted.'); return; }
        $('status').textContent = error && error.message ? error.message : 'Could not load the metrics.';
      });
  }

  function setMenu(open) {
    menuOpen = open;
    $('session-menu').hidden = !open;
    $('menu-button').setAttribute('aria-expanded', String(open));
  }

  function showSessionState() {
    $('session-state').textContent = kept
      ? 'Signed in. The token is kept for this tab only, until you sign out or close the tab.'
      : 'Signed in. The token is held in memory only; reloading the page asks for it again.';
  }

  function showDashboard() {
    $('login').hidden = true;
    $('dash').hidden = false;
    $('session').hidden = false;
    setMenu(false);
    showSessionState();
    if (timer) clearInterval(timer);
    timer = setInterval(function () { if (!document.hidden && view === 'dashboard') load(); }, 60000);
    loadBugReports();
    if (view !== 'bugs') load();
  }

  function signOut(message) {
    token = '';
    storeToken('');
    writeStored(VIEW_KEY, '');
    if (timer) clearInterval(timer);
    timer = null;
    bugReports = [];
    $('bug-new-count').textContent = '–';
    $('bug-new-count').className = 'tab-count';
    deleting = false;
    deleteTicket = '';
    $('delete-backdrop').hidden = true;
    forgetBugReport();
    showView('dashboard');
    setMenu(false);
    $('session').hidden = true;
    $('dash').hidden = true;
    $('login').hidden = false;
    $('remember').checked = false;
    $('token').value = '';
    $('login-error').textContent = message || '';
    $('token').focus();
  }

  $('login').addEventListener('submit', function (event) {
    event.preventDefault();
    token = $('token').value.trim();
    $('token').value = '';
    if (!token) return;
    storeToken($('remember').checked ? token : '');
    $('login-error').textContent = '';
    showDashboard();
  });
  $('tab-dashboard').addEventListener('click', function () { showView('dashboard'); load(); });
  $('tab-bugs').addEventListener('click', function () { showView('bugs'); loadBugReports(); });
  $('bug-refresh').addEventListener('click', loadBugReports);
  $('bug-download').addEventListener('click', downloadBugLog);
  $('bug-download-dump').addEventListener('click', downloadBugDump);
  $('bug-copy').addEventListener('click', copyBugLog);
  $('bug-close').addEventListener('click', closeBugReport);
  $('bug-status').addEventListener('change', showBugStatusMeaning);
  $('bug-status-save').addEventListener('click', saveBugStatus);
  $('refresh').addEventListener('click', load);
  $('range').addEventListener('change', load);
  $('bt-period').addEventListener('change', function () { bossTelemetry(); });
  ['ad-days'].concat(AD_FILTERS.map(function (name) { return 'ad-' + name; })).forEach(function (id) {
    $(id).addEventListener('change', loadAndroid);
  });
  ['bug-version', 'bug-build', 'bug-day', 'bug-status-filter', 'bug-feedback-filter'].forEach(function (id) { $(id).addEventListener('change', renderBugList); });
  $('signout').addEventListener('click', function () { signOut(''); });
  $('menu-button').addEventListener('click', function () {
    setMenu(!menuOpen);
    if (menuOpen) $('signout').focus();
  });
  $('bug-delete').addEventListener('click', openDelete);
  $('delete-cancel').addEventListener('click', closeDelete);
  $('delete-confirm').addEventListener('click', confirmDelete);
  $('delete-backdrop').addEventListener('click', function (event) { if (event.target === $('delete-backdrop')) closeDelete(); });
  document.addEventListener('click', function (event) {
    if (menuOpen && !$('session').contains(event.target)) setMenu(false);
  });
  document.addEventListener('keydown', function (event) {
    if (deleteTicket && event.key === 'Tab') {
      event.preventDefault();
      ($('delete-cancel') === document.activeElement ? $('delete-confirm') : $('delete-cancel')).focus();
    } else if (event.key === 'Escape' && deleteTicket) {
      closeDelete();
    } else if (event.key === 'Escape' && menuOpen) {
      setMenu(false);
      $('menu-button').focus();
    }
  });

  token = readStored(KEY);
  if (token) {
    kept = true;
    $('remember').checked = true;
    if (readStored(VIEW_KEY) === 'bugs') showView('bugs');
    showDashboard();
  }
}());
`;
