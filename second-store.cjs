'use strict';
const {DatabaseSync} = require('node:sqlite');

const DAY = 86400;
const MAX_ROWS = 120;
const ROUTER_PREFIX = '# AX18_SECOND ';

function splitRouter(body, now) {
  const rows = [], metrics = [];
  for (const line of body.split('\n')) {
    if (!line.startsWith(ROUTER_PREFIX)) {
      metrics.push(line);
      continue;
    }
    const fields = line.slice(ROUTER_PREFIX.length).split(' ');
    if (rows.length >= MAX_ROWS || fields.length !== 10 ||
        !fields.every(field => /^-?\d{1,16}$/.test(field))) return null;
    const row = fields.map(Number);
    if (!row.every(Number.isSafeInteger) || row[0] < now - 3600 || row[0] > now + 120 ||
        row.slice(1, 3).some(rtt => rtt < -2 || rtt > 1200000)) return null;
    const period = row[3];
    if ((period !== 0 && (period < 800 || period > 1200)) || row.slice(4).some(value => value < 0)) return null;
    rows.push(row);
  }
  return {rows, metrics: metrics.join('\n')};
}

function openSeconds(path) {
  const db = new DatabaseSync(path);
  db.exec(`
    PRAGMA journal_mode = WAL;
    PRAGMA synchronous = FULL;
    PRAGMA busy_timeout = 1000;
    CREATE TABLE IF NOT EXISTS router_second (
      ts INTEGER PRIMARY KEY, ali_us INTEGER NOT NULL, tencent_us INTEGER NOT NULL,
      period_ms INTEGER NOT NULL, rx_bytes INTEGER NOT NULL, tx_bytes INTEGER NOT NULL,
      rx_drop INTEGER NOT NULL, tx_drop INTEGER NOT NULL, rx_err INTEGER NOT NULL, tx_err INTEGER NOT NULL
    ) STRICT;
  `);
  const insertRouter = db.prepare(`INSERT INTO router_second VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?)
    ON CONFLICT(ts) DO NOTHING`);
  const cleanRouter = db.prepare('DELETE FROM router_second WHERE ts < ?');
  let nextClean = 0;
  return {
    write(rows, now) {
      if (!rows.length) return;
      const clean = now >= nextClean;
      db.exec('BEGIN');
      try {
        for (const row of rows) insertRouter.run(...row);
        if (clean) cleanRouter.run(now - 15 * DAY);
        db.exec('COMMIT');
      } catch (error) {
        db.exec('ROLLBACK');
        throw error;
      }
      if (clean) nextClean = now + 3600;
    },
    close() { db.close(); }
  };
}

module.exports = {splitRouter, openSeconds};
