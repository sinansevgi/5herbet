# Feeds — spec (M10)

| | |
| :--- | :--- |
| **Status** | Spec written, decisions answered (2026-12-20); building from step 2. A stub app in Extras until built. |
| **Code** | to be `components/hb_app_feeds/`; parser `components/hb_feed/` (shared pure lib); fetching in `hb_net` |
| **Logic (pure, host-tested)** | to be written: `hb_feed.h` (XML tokenizer, RSS 2.0 / Atom / OPML, entities, HTML → text), `hb_feed_store.h` (merge, keep, read state) |
| **Tests** | `tests/test_feed.cpp` (11); to be `tests/test_feed_store.cpp` |
| **Decisions** | DECISIONS 2026-10-17 (no XML library: our own parser), 2026-12-19 "The path after M9" (M10 = Feeds + Podcasts, one parser; podcasts dropped 2026-12-20), 2026-12-20 "M7 and M8 closed; M10 starts"; LESSONS 50–52 |

## 1. Purpose

Read what the user follows — blogs, news, release notes — calmly, offline,
from the publishers' own feeds, without a browser. It serves *thinking*:
a short daily read, and the latest headlines on the dashboard.
It does not fetch or render web pages, show images (v1), comment, share or
recommend. Content always comes from the publisher; FreshRSS (later) owns the
subscription list and syncs read state; the articles still come from the
publishers (LESSONS 52).

## 2. Pieces

| Piece | Where | Pure? |
| :--- | :--- | :--- |
| XML tokenizer, entities, RSS 2.0 / Atom / OPML → items, HTML → plain text with paragraphs, headings and list marks | `hb_feed` (shared lib, below the domains) | yes |
| Merge a fetch into the stored items, keep rules, read state, unread counts, item ids | `hb_feed` `hb_feed_store.h` | yes |
| HTTP GET with redirects by hand, ETag / If-Modified-Since, size cap, the fetch worker (only while fetching) | `hb_net` (service) | platform |
| Store: `feeds.json` and one items file per feed, through `hb_store` | `hb_app_feeds` via `hb_store` | platform |
| Views, keys, dialogs | `hb_app_feeds` | UI |

## 3. Views

Two views, one screen at a time (1088 × 624 work area).

**List** (opens here):

```
+-------------------+---------------------------------------------------+
| All unread    23  | ● Title of the newest item              Blog  14:05 |
| Starred        2  | ● Another item title that is long and…  News  11:30 |
|-------------------|   A read item, dimmed                   Blog  Sat   |
| Blog          12  |   …                                                 |
| News           9  |                                                     |
| Releases       2  |                                                     |
|  (! last failed)  |                                                     |
+-------------------+---------------------------------------------------+
  updated 13:58 · 3 feeds · 23 unread
```

- Left: *All unread*, then each feed with its unread count (a feed whose
  last update failed shows a mark; its dialog says why). Right: the items
  of the chosen place, newest first: unread mark, title, feed (in *All*),
  time or day.
- Empty states: no feeds — "Ctrl+N subscribes to a feed by its address, or
  open an OPML file from Files"; nothing unread — "Nothing new".
- Status line: last update, feeds, unread; "Updating 2 of 3…" while it runs;
  "No network — showing what is on the card" offline. Feeds update only
  when asked (Ctrl+U, the user's choice).

**Article**:

```
+-----------------------------------------------------------------------+
| Title of the item                                                     |
| Blog · Sun 20 Dec 14:05 · Author                                      |
|-----------------------------------------------------------------------|
| Plain text from the feed's content, paragraphs, headings, • lists…    |
|                                                                       |
| Link: https://example.com/post   (shown, not opened)                  |
+-----------------------------------------------------------------------+
```

- Opening an item marks it read. Up/Down scroll; Space pages down, and at
  the end goes to the next unread item.

Toolbar (four): **Update** (Ctrl+U), **Subscribe** (Ctrl+N), **Mark read**
(Ctrl+M, toggles), **Feed…** (Ctrl+E: rename, unsubscribe, details).

## 4. Keys and touch

| Menu | Item | Shortcut |
| :--- | :--- | :--- |
| Feeds | Update all (the only way feeds update) | `Ctrl+U` |
| Feeds | Subscribe… | `Ctrl+N` |
| Feeds | Feed details / rename / unsubscribe… | `Ctrl+E` |
| Feeds | Import OPML (open a `.opml` file in Files; `.xml`: Open with…, `Ctrl+O`) | — |
| Item | Open | `Enter` / tap |
| Item | Mark read / unread | `Ctrl+M` |
| Item | Mark all in this place read | `Ctrl+A` (asks; was `Ctrl+Alt+M` in the first spec) |
| Item | Star / unstar | `Ctrl+S` |
| View | Next / previous item (article; the toolbar shows Back, Previous, Next, Star) | `Right` / `Left` (`Ctrl+Down` / `Ctrl+Up`) |
| View | Next unread | `Space` at the end of an article |
| View | Back to the list | `Esc` |
| View | Places ↔ items | `Tab` |

Check against SHORTCUTS.md when built (`Ctrl+U` is free outside a bag lock
and Word; `Ctrl+M` is Files' Move but not global).

## 5. Dialogs

- **Subscribe** — Address (text, `https://` assumed if no scheme). OK
  fetches it on the worker; on success the feed's own title is shown and
  the feed added; a page that is not a feed: "This address is not a feed".
  A web page that names its feed in `<link rel="alternate">` is followed
  once.
- **Feed** — Title (editable), address (read-only), last update and its
  result, items kept; *Unsubscribe* (asks; deletes the feed's items file,
  not starred items' text — they move to *Starred*).
- **Mark all read** — "Mark 23 items read?" Yes / Esc.

## 6. Data

```
/sd/5herbet/feeds/feeds.json         {schema:1, feeds:[{id, url, title, etag,
                                      lastModified, updatedUtc, okUtc, error}]}
/sd/5herbet/feeds/items/<id>.json    {schema:1, items:[{id, title, link, author,
                                      dateUtc, text, read, starred}]}
```

- Through `hb_store` (atomic, recovery, unknown fields kept). Writes on the
  worker / alert-daemon flush, never on the UI task.
- Item id: the feed's `guid` / Atom `id`; else the link; else a hash of
  title + date.
- Kept per feed: the newest 200 items or 60 days, whichever is more;
  starred items always. Text capped at 64 KB per item (cut at a paragraph,
  "…").
- No card: the app says "Feeds need the card" and offers nothing else.

## 7. Rules

- R1. A feed that fails to parse changes nothing (all-or-nothing).
- R2. Unknown inline tags are dropped, their text kept.
- R3. Entities: the five XML names and numeric references; any other
  named entity is HTML (in content) and decoded from a small table, else
  kept as written.
- R4. CDATA is text, never parsed.
- R5. A re-fetched item keeps its read and starred state; a changed title
  or text is updated in place without making it unread.
- R6. Items older than the keep rule are dropped on merge; starred never.
- R7. A 304 (ETag / If-Modified-Since) changes nothing but `updatedUtc`.
- R8. Redirects are followed by hand, at most 5; a permanent one (301/308)
  updates the stored address.
- R9. A body over the cap (2 MB) is refused: "This feed is too large".
- R10. Dates: RFC 822 (RSS) and RFC 3339 (Atom) parsed to UTC; an item
  with no date takes the fetch time once and keeps it. A date more than a day in the future counts as no date
  (first sight; DECISIONS "FreshRSS sync: articles from FreshRSS").
- R11. HTML content becomes text: block tags → paragraph breaks, `<li>` → "• ",
  `<h1>`–`<h6>` → a heading line, `<br>` → line break, `<script>` /
  `<style>` dropped with their text, whitespace collapsed.
- R12. OPML import adds every `outline` with `xmlUrl` not already present.
- R13. With a FreshRSS account, the list is FreshRSS's (§7a); read and
  starred changes are queued and sent at the next Ctrl+U; a queued change
  wins over the state fetched in the same run.

## 7a. Sync with FreshRSS (step 7; DECISIONS "FreshRSS sync: the answers")

FreshRSS's Google Reader API (`<server>/api/greader.php`; on the user's LAN
`http://192.168.1.10:8089`). FreshRSS **owns the subscription list**; the
Tab5 still fetches every article from the publisher (LESSONS 52). Read and
starred sync both ways.

**Account.** Feeds menu → *FreshRSS account…*: Server, User, API password
(the FreshRSS "API password", not the web one), *Sign in* tests it. Kept in
NVS (`hb::settings` blobs `frUrl`, `frUser`, `frPass`; never on the card,
PROJECT.md §7). *Sign out* forgets them; the list on the card stays as the
device's own.

**When.** Ctrl+U only. With an account, Ctrl+U is: (1) sign in if needed,
send queued read / starred changes, sync the list; (2) update each feed from
its publisher, as now; (3) fetch FreshRSS's read and starred state and
match new items. Opening an article between runs queues its read mark.

**API calls** (fields as FreshRSS sends them, DECISIONS):
- `POST accounts/ClientLogin` (Email, Passwd) → `Auth=<user>/<hash>` line;
  later calls send `Authorization: GoogleLogin auth=<that>`. `GET
  reader/api/0/token` → T, for edit-tag. A 401 signs out of the session
  (not the account) and says "FreshRSS refused the password".
- `GET reader/api/0/subscription/list?output=json` → `subscriptions[]`:
  `id` ("feed/52"), `title`, `url` (the feed's address).
- `POST reader/api/0/subscription/quickadd` (quickadd=url) → `streamId`;
  `POST reader/api/0/subscription/edit` (ac=unsubscribe, s=feed/N).
- `POST reader/api/0/edit-tag` (T, i=…, a= / r= `user/-/state/com.google/read`
  or `…/starred`), at most 100 ids a call.
- `GET reader/api/0/stream/items/ids` (s=reading-list, xt=read, ot=60 days
  ago, n=5000) → unread ids; (s=starred, n=1000) → starred ids. Ids are
  decimal; edit-tag takes them as they are.
- `POST reader/api/0/stream/items/contents` (i=…, up to 50 a call) → items
  with `id` (tag form, 16 hex), `origin.streamId`, `canonical[0].href`,
  `title`, `published`. The body (`summary`) is ignored.

**Matching.** The API never gives the publisher's guid, so a FreshRSS item
is the device item of the same feed with the same link; else the same title
and published time (± 1 day). A device item keeps its FreshRSS id (`fr`,
decimal) once matched. FreshRSS ids grow with time: each feed keeps the
highest id it has examined (`frHigh`), so only newer ones are fetched. A
FreshRSS item that matches nothing yet is kept on a short per-feed list
(`frWait`: id, link, title, published; newest 200, 60 days) and matched
when the publisher's update brings the item.

**List sync.** Feeds pair by FreshRSS id, else by address. A FreshRSS feed
the device lacks is added (its id, title, address); a device feed FreshRSS
lacks is removed with its items — except on the **first sync**, when they
are listed in a dialog: *Add these N feeds to FreshRSS?* Yes → quickadd each;
No → removed from the Tab5. Asked once per account. A FreshRSS address
change moves the device's feed (R8 in reverse).

**Edits with an account.** Subscribe and OPML import quickadd to FreshRSS,
then add locally with the returned id; Unsubscribe is `subscription/edit
ac=unsubscribe`, then local. No network or no server: refused, nothing
changed ("FreshRSS is not reachable").

**State.** For an item with an `fr` id: read = not in the unread set (when
its id is newer than the window), starred = in the starred set — unless it
has a queued change (`syncRead` / `syncStar`), which was sent first and wins.
A queued change is cleared only when FreshRSS answered OK.

**What the device keeps** (DECISIONS "FreshRSS sync: first use"): unread
and starred only — FreshRSS's unread and starred, plus the publisher's items
FreshRSS has not seen yet; a read item goes at the next Ctrl+U. What the
publishers do not bring (the feed fails to load, or no longer lists it) of
FreshRSS's unread and starred comes from FreshRSS's own copy.

**Categories.** A feed's first FreshRSS category is its `cat`; the list shows
All unread, Starred, the categories (choose: its items, and its feeds open
under it), then feeds without one. At most 250 feeds; more are counted, not
taken.

**Failures.** Any FreshRSS step failing leaves the feeds updating from the
publishers as without an account; the toast says which part failed;
nothing queued is lost.

## 8. Edge cases

No card (above) · no network: the list shows what is stored, Update says
"No network" · clock not set: updates still run, dates from the feed; the
"updated" line waits for a trusted clock · empty feed: kept, "No items" ·
very large feed: R9 · a feed that times out: the others go on, its mark
shows · the same feed added twice: refused, "Already subscribed" · the
store changed while the view is open: the 400 ms poll rebuilds.

## 9. Decisions (asked 2026-12-20, DECISIONS "Feeds: spec and its answers")

| # | Question | Answer (the user) |
| :-: | :--- | :--- |
| 1 | Order inside M10 | **Feeds first**, then podcasts in Listen, then sync — *podcasts dropped 2026-12-20: Feeds, then FreshRSS sync* |
| 2 | Article text | **The feed's own text only** — no page fetch, no images in v1 |
| 3 | When feeds update | **Ctrl+U only** — no update on opening, none in the background |
| 4 | FreshRSS: who owns the subscription list | **FreshRSS** (the user, 2026-12-20): a sync makes the device's list match it; content still comes from the publishers. What Subscribe / Unsubscribe / OPML do with an account set up: open, asked at the sync step (DECISIONS "FreshRSS owns the subscription list") |

## 10. Tests

Host (`test_feed.cpp`): RSS 2.0, Atom, OPML fixtures; a broken document at
every truncation point refuses whole; inline tags keep text; entities and
CDATA; HTML → text (blocks, lists, headings, script dropped); RFC 822 / 3339
dates incl. zones and two-digit years; item id fallback. (`test_feed_store.cpp`):
merge keeps read / starred; keep rule with starred; 304; redirect updates the
address; duplicate subscription refused.

Hardware: subscribe to three real feeds (one RSS, one Atom, one behind a
redirect); update twice (second answered 304); open, read, next unread;
Wi-Fi off → "No network" and the stored items still read; a 20-cycle
open/close soak flat; the worker's stack headroom after a large feed; the
log clean.

## 11. Build order

| # | Step | Ends in |
| :-: | :--- | :--- |
| 1 | This spec and the open decisions answered | written |
| 2 | `hb_feed`: tokenizer, entities, RSS / Atom / OPML, HTML → text, dates | **done 2026-12-20: host-tested (11 tests)** |
| 3 | `hb_net` fetch: GET, redirects by hand, ETag, size cap, worker | **done 2026-12-20: ran on hardware** (console `fetch <url>`; DECISIONS "The fetcher") |
| 4 | `hb_feed_store` merge rules + the store files | **done 2026-12-20: host-tested (6 tests), ran on hardware** (console `feeds …`; DECISIONS "The Feeds store") |
| 5 | Feeds app: list, article, subscribe, update, mark read, star | **done 2026-12-20: ran on hardware** (captured; 20-cycle soak flat; DECISIONS "The Feeds screen") |
| 6a | OPML import from Files (`.opml` opens in Feeds; `.xml` by Open with…) | **done 2026-12-20: host-tested (2 tests), ran on hardware** (DECISIONS "OPML import") |
| 6b | Dashboard headlines widget | **done 2026-12-21: ran on hardware** (captured; DECISIONS "The Headlines widget") |
| 7 | Sync with FreshRSS: the subscription list (FreshRSS's) and read state | **done 2026-12-20/21: host-tested, ran on hardware** with the user's server (DECISIONS "FreshRSS sync: …") |

Podcasts in Listen and gpodder sync were dropped on 2026-12-20. `hb_feed`
still reads enclosures (a feed may carry them); nothing downloads them.
