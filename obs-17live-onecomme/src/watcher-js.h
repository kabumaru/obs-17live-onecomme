// 17LIVE公式のコメントドックに注入する監視スクリプト
#pragma once
static const char *WATCHER_JS = R"JS(
(() => {
  window.__onecomme17 = { PORT: __PORT__, TOKEN: '__TOKEN__' };
  if (window.__onecomme17Hooked) return;
  window.__onecomme17Hooked = true;

  const pictureUrl = (picture) => {
    if (typeof picture !== 'string' || !picture) return '';
    return /^https?:\/\//.test(picture) ? picture : `https://cdn.17app.co/THUMBNAIL_${picture}`;
  };

  // 届いた順番のまま、1件ずつプラグイン本体へ渡す
  let chain = Promise.resolve();
  const send = (kind, user, text, extra = {}) => {
    const body = JSON.stringify({
      kind,
      text,
      userId: String(user?.userID || ''),
      name: String(user?.displayName || ''),
      picture: pictureUrl(user?.picture),
      isStreamer: user?.isStreamer === true,
      time: new Date().toISOString(),
      ...extra,
    });
    chain = chain.then(() => {
      const c = window.__onecomme17;
      return fetch(`http://localhost:${c.PORT}/push?token=${c.TOKEN}`, { method: 'POST', mode: 'no-cors', body });
    }).catch((e) => console.warn('[onecomme17]', e));
  };

  const handle = (raw) => {
    if (typeof raw !== 'string') return;
    let msg;
    try { msg = JSON.parse(raw); } catch { return; }
    const p = msg?.payload;
    if (msg?.type !== 'ably_chat_message' || !p) return;
    if (p.type === 3) { // コメント
      const m = p.commentMsg;
      if (!m || m.isInvisible || typeof m.content !== 'string' || !m.content.trim()) return;
      send('comment', m.displayUser, [...m.content].slice(0, 500).join(''));
    } else if (p.type === 13 || p.type === 32) { // ギフト・ラッキーバッグ
      const g = p.giftMsg;
      if (g && !g.isInvisible) queueGift(g);
    } else if (p.type === 47) { // Poke
      const k = p.pokeInfo;
      if (!k) return;
      if (k.receiverGroup === 2) send('poke', { displayName: 'ライバー', isStreamer: true }, '全員にPokeしました');
      else if (k.sender) send('poke', k.sender, k.isPokeBack ? 'Pokeを返しました' : 'Pokeしました');
    } else if (p.type === 28) { // いいね
      const r = p.reactMsg;
      if (r?.type === 2) send('like', r.userInfo || r.displayUser, 'いいねしました');
    } else if (p.type === 18) { // 参加・シェア(シェアは本文から推定)
      const m = p.commentMsg;
      if (!m || m.isInvisible) return;
      if (/シェア|共有|share|分享/i.test(m.content || '')) send('share', m.displayUser, 'シェアしました');
      else if (firstJoin(m.displayUser)) send('join', m.displayUser, '参加しました');
    } else if (p.type === 27) { // 入室アニメーション付きの参加
      const m = p.subscriberEnterMsg || p.enterAnimationMsg;
      if (m && firstJoin(m)) send('join', m, '参加しました');
    } else if (p.type === 79) { // エール(応援スコア)
      const r = p.laborReceiveRewardMsg;
      if (r?.value === undefined) return;
      const score = Number(r.value);
      send('yell', r.userInfo, score === 1 ? 'ナイスエール' : score === 10 ? 'フルエール' : `エール ${r.value}`);
    }
  };

  // 同じ人の参加通知が2種類届いても1回だけ送る
  const joined = new Map();
  const firstJoin = (user) => {
    const key = user?.userID || user?.displayName;
    if (!key) return false;
    const last = joined.get(key) || 0;
    joined.set(key, Date.now());
    return Date.now() - last > 10000;
  };

  // 同じ人の同じギフトの連打は、途切れてから「×個数」の1件にまとめる
  const GIFT_WINDOW_MS = 1500;
  const pendingGifts = new Map();
  const queueGift = (g) => {
    const user = g.displayUser;
    const key = `${user?.userID || user?.displayName || ''}|${g.giftID || ''}`;
    let e = pendingGifts.get(key);
    if (!e) {
      e = { count: 0, points: 0, unpriced: 0, timer: 0, info: giftInfo(g.giftID) };
      pendingGifts.set(key, e);
    }
    e.count += 1;
    if (Number(g.point) > 0) e.points += Number(g.point);
    else e.unpriced += 1;
    clearTimeout(e.timer);
    e.timer = setTimeout(async () => {
      pendingGifts.delete(key);
      const info = await e.info;
      const giftName = info?.name || 'ギフト';
      send('gift', user, e.count > 1 ? `${giftName} ×${e.count}` : giftName, {
        giftId: String(g.giftID || ''),
        giftName,
        giftCount: e.count,
        coins: e.points + e.unpriced * (Number(info?.point) || 0),
      });
    }, GIFT_WINDOW_MS);
  };

  const giftInfo = async (giftID) => {
    if (!giftID) return null;
    try {
      const res = await fetch('/lapi', {
        method: 'POST',
        headers: { 'Content-Type': 'application/json' },
        body: JSON.stringify({ action: 'getGift', giftID }),
      });
      return await res.json();
    } catch {
      return null;
    }
  };

  // WebSocketの受信データが読まれる瞬間を横から観測する。
  // 元のgetterを必ず呼ぶので、棒読み・弾幕プラグインと同時に使える
  const seen = new WeakSet();
  const desc = Object.getOwnPropertyDescriptor(MessageEvent.prototype, 'data');
  Object.defineProperty(MessageEvent.prototype, 'data', {
    ...desc,
    get() {
      const value = desc.get.call(this);
      if (this.target instanceof WebSocket && !seen.has(this)) {
        seen.add(this);
        try { handle(value); } catch (e) { console.warn('[onecomme17]', e); }
      }
      return value;
    },
  });
})();
)JS";
