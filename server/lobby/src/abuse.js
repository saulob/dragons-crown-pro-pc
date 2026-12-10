// In-memory abuse limits of the lobby. Nothing here is written to SQL: a limit that cost a write per hit would defeat
// its purpose.
export const PROTECTION = {
  sessionWindowMs: 10 * 60 * 1000,
  seenRefreshMs: 15 * 60 * 1000,
  rejectWindowMs: 10 * 60 * 1000,
  hello: { burst: 12, perSecond: 1 / 15 },
  roomCreateAccount: { burst: 6, perSecond: 1 / 20 },
  roomCreateAddress: { burst: 20, perSecond: 1 / 6 },
  roomJoinAccount: { burst: 20, perSecond: 1 / 5 },
  publicEndpoint: { burst: 8, perSecond: 1 / 30 },
  publicEndpointAccount: { burst: 8, perSecond: 1 / 30 },
  publicEndpointTarget: { burst: 24, perSecond: 1 / 5 },
  partyReportAll: { burst: 30, perSecond: 1 / 30 },
  // A report carries up to 20 results; a client sends one when a fight ends, or its backlog after a reconnect.
  bossReportAll: { burst: 200, perSecond: 2 },
  bossReportAccount: { burst: 10, perSecond: 1 / 30 },
  bossReportAddress: { burst: 30, perSecond: 1 / 10 },
  // A report is one finished game run; a client sends its backlog, at most 10 reports, when the launcher opens.
  deviceReportAll: { burst: 100, perSecond: 1 },
  deviceReportAccount: { burst: 4, perSecond: 1 / 60 },
  deviceReportAddress: { burst: 12, perSecond: 1 / 20 },
  // A page, a filter, Find Me or Refresh is one read; the launcher never polls.
  leaderboardAll: { burst: 400, perSecond: 20 },
  leaderboardAccount: { burst: 40, perSecond: 1 },
  leaderboardAddress: { burst: 90, perSecond: 2 },
  partyReportAccount: { burst: 3, perSecond: 1 / 120 },
  partyReportAddress: { burst: 12, perSecond: 1 / 30 },
  commsReportAll: { burst: 30, perSecond: 1 / 30 },
  commsReportAccount: { burst: 3, perSecond: 1 / 120 },
  commsReportAddress: { burst: 12, perSecond: 1 / 30 },
  incidentAll: { burst: 40, perSecond: 1 / 3 },
  incidentAccount: { burst: 8, perSecond: 1 / 60 },
  incidentAddress: { burst: 16, perSecond: 1 / 30 },
  incidentLookupAll: { burst: 200, perSecond: 2 },
  incidentStatusAddress: { burst: 20, perSecond: 1 / 15 },
  incidentReadAddress: { burst: 10, perSecond: 1 / 30 },
  incidentFeedbackAddress: { burst: 10, perSecond: 1 / 30 },
  incidentDumpAddress: { burst: 12, perSecond: 1 / 20 },
  lobbyPublishAccount: { burst: 6, perSecond: 1 / 10 },
  lobbyListAccount: { burst: 6, perSecond: 1 / 5 },
  lobbyListAddress: { burst: 60, perSecond: 3 },
  lobbyRequestAccount: { burst: 10, perSecond: 1 / 15 },
  stateWriteAccount: { burst: 40, perSecond: 1 },
  stateWriteAddress: { burst: 160, perSecond: 4 },
  friendWriteAccount: { burst: 20, perSecond: 1 / 3 },
  friendWriteAddress: { burst: 60, perSecond: 1 },
  appearanceAccount: { burst: 10, perSecond: 1 / 30 },
  appearanceAddress: { burst: 40, perSecond: 1 / 5 },
  refusedRequests: { burst: 30, perSecond: 1 / 2 },
  // The client sends one request before sign-in (hello, or a bug report lookup); "ping" never reaches the lobby.
  preHelloFrames: 3,
  trackedKeys: 4096,
};

export class RateLimiter {
  constructor(spec, maxKeys = PROTECTION.trackedKeys) {
    this.spec = spec;
    this.maxKeys = maxKeys;
    this.buckets = new Map();
  }

  tokens(key, now) {
    const [tokens, last] = this.buckets.get(key) ?? [this.spec.burst, now];
    return Math.min(this.spec.burst, tokens + (Math.max(0, now - last) / 1000) * this.spec.perSecond);
  }

  allows(key, now) {
    return this.tokens(key, now) >= 1;
  }

  take(key, now) {
    const tokens = this.tokens(key, now);
    if (tokens < 1) return false;
    this.buckets.delete(key);
    if (this.buckets.size >= this.maxKeys) this.prune(now);
    this.buckets.set(key, [tokens - 1, now]);
    return true;
  }

  // Idle keys are as good as new ones; if every key is busy the oldest go.
  prune(now) {
    for (const key of [...this.buckets.keys()]) {
      if (this.tokens(key, now) >= this.spec.burst) this.buckets.delete(key);
    }
    for (const key of this.buckets.keys()) {
      if (this.buckets.size < this.maxKeys) break;
      this.buckets.delete(key);
    }
  }
}
