"""
Local DeFi Data Server Fetcher
Uniswap and Curve pools, liquidity, quotes and history, Aave V3, Aave V4 and Morpho lending and borrowers, wallet
positions -
from your own DeFi data server.
No API key required, but the local server must be running (FINCEPT_DEFI_URL, optional FINCEPT_DEFI_TOKEN).

Usage: defi_data.py <command> [arguments] [--chain=N] [--block=B]

Required arguments come first, so a common call stays short. --chain (default 1) and --block
(latest | finalized | number | 0x-hex) are named options and may stand anywhere after the command.

    chains
    head
    token <address>
    pools <token_a> <token_b> [protocol] [--limit=N] [--offset=N]
                                                      protocols: uniswap, uniswap_v2/v3/v4, curve; default all
                                                      --limit: Curve pools returned (deepest first, up to 25) and
                                                      v4 pools per page (up to 200 with uniswap or uniswap_v4)
                                                      --offset: v4 pools to skip; other pools are on every page
    curve_pools [limit] [offset]                      every Curve pool, limit up to 50
    pool <pool_id>
    liquidity <pool_id> [range_pct] [bins]            Uniswap: range_pct 0.01..99.99 or full; bins 0..1000
    liquidity <pool_id> [--token_in=A] [--token_out=A] [--sizes_pct=1,5]
                                                      Curve: composition and slippage ladder
    quotes <pool_id> <token_in> <amounts> [--token_out=A]
                                                      raw integer amounts, comma-separated; a Curve pool
                                                      with more than 2 coins needs --token_out
    aave_reserves [asset]
    aave_v4_reserves                                  Aave v4 (Ethereum): the reserves of every spoke
    morpho_markets [limit] [offset] [--loan=A] [--collateral=A] [--listed=true|false]
    morpho_market <market_id>
    morpho_vaults [limit] [offset] [--asset=A]
    morpho_vault <address>
    positions <wallet> [protocols]                    protocols: aave-v3,morpho
    pool_history <pool_id> [--from=T] [--to=T] [--interval=1h|1d]
                                                      Uniswap only: OHLC (token1 per token0), volumes, fees, liquidity
    aave_history <asset> [--from=T] [--to=T] [--interval=1h|1d]
    morpho_history <market_id> [--from=T] [--to=T] [--interval=1h|1d]
                                                      rates, utilisation and totals. T: unix seconds or ISO date
                                                      (UTC). Default the last 7 days by 1h; at most 31 days (1h)
                                                      or 92 days (1d). An hour without a swap has no price
    borrowers <aave-v3|aave-v4|morpho> [limit] [--sort=hf|debt|debt_usd] [--max_hf=X] [--min_debt=X]
              [--min_debt_usd=X] [--bad_debt=include|exclude] [--abandoned=include|exclude] [--market=ID]
              [--build=yes] [--live]
                                                      default: by health factor, small debts left out. --min_debt is
                                                      in USD (Aave) or the loan token (Morpho: needs --market, as
                                                      does --sort=debt). Across Morpho markets compare in USD with
                                                      --sort=debt_usd or --min_debt_usd, which leave out debts
                                                      without a price and, unless --abandoned=include, debts in
                                                      abandoned markets (full for long: debts on paper). Morpho
                                                      only: debt_usd, min_debt_usd, abandoned, market.
                                                      --build=yes: allow the job that first builds the server's
                                                      borrower index (long, many node requests).
                                                      --live: positions brought to the latest block, with an
                                                      audit against the contracts (the first call may be a job).
                                                      Aave v4: a row is a wallet in one spoke, --market is a
                                                      spoke's address (see aave_v4_reserves)

pool_history, aave_history, morpho_history and borrowers may need a server job. The command waits for it
up to --wait=SECONDS (default 60, 0..90); if it is not done, the answer is an error that names the job and
its progress: repeat the same call later.

Numbers ending in _pct are percentages, _usd are US dollars, _raw are exact integer strings in the
token's smallest unit. A null is unknown, not zero.
"""
import json
import os
import re
import sys
import time
from datetime import datetime, timezone

import requests

import fincept_connector as fc

SERVICE = "DeFi data server"
DEFAULT_URL = "http://127.0.0.1:8090"
TOKEN_ENV = "FINCEPT_DEFI_TOKEN"
CONNECT_TIMEOUT_S = 5
TIMEOUT_S = 30
HEAVY_TIMEOUT_S = 60  # first reads of pools, liquidity maps, lists and wallets
DEFAULT_WAIT_S = 60  # for a server job, counted from the start of the command
MAX_WAIT_S = 90
RUN_BUDGET_S = 110  # the terminal stops a connector at 120 s

_BORROWER_INDEX = {"aave-v3": "aave-v3-borrowers", "aave-v4": "aave-v4-borrowers", "morpho": "morpho-borrowers"}
_DYNAMIC_FEE = 0x800000  # a v4 pool key's fee when each swap has its own

START_HINT = ("Start it from the loom_pro checkout: copy config.defi.example.toml to config.toml and run "
              "`cargo run --release --bin dataserver`. If it listens somewhere other than the default, "
              "set FINCEPT_DEFI_URL.")

_ADDRESS = re.compile(r"^0x[0-9a-fA-F]{40}$")
_HASH = re.compile(r"^0x[0-9a-fA-F]{64}$")
_UINT = re.compile(r"^[0-9]+$")
_BLOCK = re.compile(r"^(?:latest|finalized|[0-9]+|0x[0-9a-fA-F]+)$")
_DECIMAL = re.compile(r"^[0-9]+(?:\.[0-9]+)?$")


class Failure(Exception):
    def __init__(self, message, code, **extra):
        super().__init__(message)
        self.payload = {"error": message, "code": code, **extra}


# ── HTTP ──────────────────────────────────────────────────────────────────────

def _base_url():
    return (os.environ.get("FINCEPT_DEFI_URL", "").strip() or DEFAULT_URL).rstrip("/")


def _token():
    return os.environ.get(TOKEN_ENV, "").strip()


def _clean(text):
    """Server text without the configured URL, the token or any other address."""
    text = fc.scrub(text, _token()).replace(_base_url(), "***")
    token = _token()
    if token:
        text = text.replace(token, "***")
    return re.sub(r"(?i)\b(?:https?|wss?)://\S+", "***", text)[:300]


_OVER_LIMIT = {
    "rate_limited": "Too many requests to the server",
    "budget_exhausted": "Your budget of node requests on the server is spent (cached answers are still served)",
    "limit_exceeded": "You already have as much running on the server as you may",
}


def _wait_text(seconds):
    if seconds is None:
        return "later"
    return f"in {seconds} s" if seconds < 120 else f"in about {round(seconds / 60)} min"


def _get(path, params=None, timeout=TIMEOUT_S, job=False):
    """The JSON body of GET /defi/v1/<path>; raises Failure. Never follows a redirect.
    With `job`, a 202 naming a job is returned as well."""
    # No urllib3 retry policy: it turns a 429/503 with Retry-After into an exception without the status.
    session = requests.Session()
    # No proxy or netrc from the environment: the token goes to the configured URL only.
    session.trust_env = False
    token = _token()
    headers = {"Authorization": f"Bearer {token}"} if token else {}
    try:
        response = session.get(f"{_base_url()}/defi/v1/{path}", params=params, headers=headers,
                               timeout=(CONNECT_TIMEOUT_S, timeout), allow_redirects=False)
    # The exception texts below carry the URL (or the token header), so none of them is repeated.
    except requests.exceptions.ConnectTimeout:
        raise Failure(f"The {SERVICE} is not running or cannot be reached. {START_HINT}", "upstream_down")
    except requests.exceptions.Timeout:
        raise Failure(f"The {SERVICE} did not answer within {timeout} s. A first read can be slow - "
                      "try again.", "upstream_down")
    except requests.exceptions.ConnectionError:
        raise Failure(f"The {SERVICE} is not running or cannot be reached. {START_HINT}", "upstream_down")
    except Exception:
        raise Failure(f"Could not send the request to the {SERVICE}: check FINCEPT_DEFI_URL and "
                      f"{TOKEN_ENV}", "bad_args")

    status = response.status_code
    try:
        body = response.json()
    except ValueError:
        body = None
    if status == 200 and isinstance(body, dict):
        return body
    if job and status == 202 and isinstance(body, dict) and isinstance(body.get("job_id"), int):
        return body
    if 300 <= status < 400:
        raise Failure(f"The {SERVICE} answered with a redirect (HTTP {status}), which is not followed: "
                      "check FINCEPT_DEFI_URL", "upstream_down")

    msg = _clean(body.get("msg") or "") if isinstance(body, dict) else ""
    detail = f": {msg}" if msg else ""
    extra = {}
    retry = response.headers.get("Retry-After", "")
    if retry.isdigit():
        extra["retry_after_s"] = int(retry)
    kind = body.get("error") if isinstance(body, dict) else None
    if status == 429 and kind in _OVER_LIMIT:
        wait = _wait_text(extra.get("retry_after_s"))
        raise Failure(f"{_OVER_LIMIT[kind]} (HTTP 429 {kind}){detail}. Try again {wait}.", "rate_limited", **extra)
    if status == 403 and kind == "forbidden":
        raise Failure(f"The {SERVICE} does not allow this for your token (HTTP 403 forbidden){detail}: check the role "
                      f"of {TOKEN_ENV}", "auth_failed", env_key=TOKEN_ENV)
    if status in (401, 403):
        raise Failure(f"The {SERVICE} refused access (HTTP {status}): check {TOKEN_ENV}{detail}",
                      "auth_failed", env_key=TOKEN_ENV)
    if status == 400:
        code = "bad_args"
    elif status == 404 and not msg:
        code = "not_supported"
        detail = ": the server has no such route - is it an older version, or is FINCEPT_DEFI_URL another service?"
    elif status == 404:
        code = "not_supported" if "not configured" in msg else "no_data"
    elif status == 422:
        code = "no_data"
    elif status == 429:
        code = "rate_limited"
    elif status == 501:
        code = "not_supported"
    elif status >= 500:
        code = "upstream_down"
    else:
        code = "unknown"
        if status == 200:
            detail = ": the answer is not JSON - is FINCEPT_DEFI_URL another service?"
    raise Failure(f"{SERVICE} HTTP {status}{detail}", code, **extra)


# ── Jobs ──────────────────────────────────────────────────────────────────────

def _progress(job):
    done, total = job.get("done") or 0, job.get("total") or 0
    if not total:
        return f"{job.get('state')}, progress not known yet"
    return f"{job.get('state')}, {done} of {total} steps ({done * 100 // total}%)"


def _pending(job_id, job, waited):
    repeat = ""
    key = str(job.get("key") or "").split(":")
    if key[0] == "history" and len(key) >= 5:
        repeat = f" (the window is --from={key[-2]} --to={key[-1]})"
    if job.get("state") == "done":
        said = f"{SERVICE} job {job_id} finished, but the server has started further jobs for this call"
    else:
        said = (f"{SERVICE} job {job_id} is {_progress(job)} after waiting {waited} s. It keeps running on the "
                "server")
    return Failure(f"Not ready yet: {said}: repeat the same call later{repeat}.", "no_data",
                   job_id=job_id, retry_after_s=30)


def _job_get(opts, path, **params):
    """GET a route that may answer 202: poll its job until --wait seconds after the command began, then
    ask again. Only the job is polled; the route is asked again only after a job finished."""
    started = opts["started"]
    deadline = started + opts["wait"]
    query = _query(opts, **params)
    body = _get(f"{opts['chain']}/{path}", query, HEAVY_TIMEOUT_S, job=True)
    asked, pause = 1, 0.5
    while "job_id" in body:
        job_id = body["job_id"]
        while True:
            try:
                job = _get(f"jobs/{job_id}", timeout=10)
            except Failure as e:
                extra = {k: v for k, v in e.payload.items() if k not in ("error", "code")}
                raise Failure(f"Lost track of server job {job_id} ({e.payload['error'].rstrip('.')}). Repeat the same call.",
                              e.payload["code"], job_id=job_id, **extra)
            state = job.get("state")
            if state == "done":
                break
            if state in ("failed", "cancelled"):
                why = f": {_clean(job['error'])}" if job.get("error") else ""
                over = job.get("error_code") in _OVER_LIMIT
                again = "Repeat the call later" if over else "Repeating the call"
                raise Failure(f"Server job {job_id} {state}{why}. {again}{':' if over else ''} "
                              f"{'it' if over else 'starts it again, and it'} continues from where it got to.",
                              "rate_limited" if over else "upstream_down", job_id=job_id)
            left = deadline - time.monotonic()
            if left <= 0:
                raise _pending(job_id, job, round(time.monotonic() - started))
            time.sleep(min(pause, left))
            pause = min(pause * 2, 3)
        # A second job can follow (more hours became final, an index to catch up), but not without end.
        if asked >= 3:
            raise _pending(job_id, job, round(time.monotonic() - started))
        asked += 1
        budget = RUN_BUDGET_S - (time.monotonic() - started)
        body = _get(f"{opts['chain']}/{path}", query, max(10, min(HEAVY_TIMEOUT_S, int(budget))), job=True)
    return body


# ── Values ────────────────────────────────────────────────────────────────────

def _pct(fraction):
    return None if fraction is None else fraction * 100


def _bps(value):
    value = fc.number(value)
    return None if value is None else value / 100


def _amount(row, name, amount, usd=True):
    """Columns <name>, <name>_usd and <name>_raw from a server amount object (or null)."""
    amount = amount or {}
    row[name] = amount.get("value", amount.get("amount"))
    if usd:
        row[f"{name}_usd"] = amount.get("usd")
    row[f"{name}_raw"] = amount.get("raw")


def _text(items):
    if not items:
        return None
    return "; ".join(i if isinstance(i, str) else json.dumps(i) for i in items)


def _symbol(token):
    return (token or {}).get("symbol")


def _pair(a, b):
    return f"{_symbol(a) or '?'}/{_symbol(b) or '?'}"


def _result(body, data, **extra):
    """The connector payload: rows (or named tables) plus block, time and source of the read."""
    out = {"data": data}
    if "block" in body:
        out.update({"chain": body.get("chain"), "block": body.get("block"),
                    "block_hash": body.get("block_hash"), "time": fc.epoch_iso(body.get("ts")),
                    "age_s": body.get("age_s"), "cached": body.get("cached"), "source": body.get("source")})
    out.update({k: v for k, v in extra.items() if v is not None})
    return out


# ── Arguments ─────────────────────────────────────────────────────────────────

def _address(value, what="address"):
    if not _ADDRESS.match(value):
        raise Failure(f"Invalid {what}: expected 0x followed by 40 hex characters", "bad_args")
    return value


def _pool_id(value):
    if not (_ADDRESS.match(value) or _HASH.match(value)):
        raise Failure("Invalid pool id: expected a 0x address (40 hex characters) or a Uniswap v4 "
                      "pool id (64 hex characters)", "bad_args")
    return value


def _uint(value, what):
    if not _UINT.match(value):
        raise Failure(f"Invalid {what}: expected a whole number", "bad_args")
    return value


def _arg(args, index):
    """The optional positional argument at `index`; "" counts as not given."""
    return args[index] if len(args) > index and args[index] != "" else None


def _query(opts, **params):
    params["block"] = opts.get("block")
    return {k: v for k, v in params.items() if v is not None}


def _chain_get(opts, path, timeout=TIMEOUT_S, **params):
    return _get(f"{opts['chain']}/{path}", _query(opts, **params), timeout)


# ── Commands ──────────────────────────────────────────────────────────────────

def cmd_chains(args, opts):
    body = _get("chains")
    return _result(body, [{"chain": c.get("chain"), "protocols": ", ".join(c.get("protocols") or [])}
                          for c in body.get("chains", [])])


def cmd_head(args, opts):
    body = _chain_get(opts, "head")
    data = body["data"]
    rows = []
    for tag, block in (("head", data), ("finalized", data.get("finalized"))):
        if block:
            rows.append({"tag": tag, "number": block.get("number"), "time": fc.epoch_iso(block.get("ts")),
                         "hash": block.get("hash")})
    return _result(body, rows)


def cmd_token(args, opts):
    body = _chain_get(opts, f"tokens/{_address(args[0], 'token address')}")
    return _result(body, [body["data"]])


def _has_no_liquidity(pool):
    if "coins" in pool:
        balances = [(c.get("balance") or {}).get("raw") for c in pool["coins"]]
        return bool(balances) and all(b == "0" for b in balances)
    if pool.get("liquidity") is not None:
        return pool["liquidity"] == "0"
    return any((pool.get(k) or {}).get("raw") == "0" for k in ("reserve0", "reserve1"))


def _price_columns(row, pool, empty):
    """Price columns. A pool without liquidity keeps a leftover price that nobody can trade at: it is
    moved out of `price` into `stale_price`."""
    row["market_price"] = not empty
    row["price"] = None if empty else pool.get("price")
    row["price_inverse"] = None if empty else pool.get("price_inverse")
    row["stale_price"] = pool.get("price") if empty else None
    row["note"] = "no liquidity: the pool's price is not a market price" if empty else None


def _coin_prices(pool):
    """A Curve crypto pool's oracle prices, each coin in coin 0."""
    symbols = {c.get("index"): c.get("symbol") for c in pool.get("coins") or []}
    prices = pool.get("price_oracle") or []
    return "; ".join(f"{symbols.get(p.get('index'))}={p.get('price')} {symbols.get(0)}" for p in prices) or None


def _curve_row(pool):
    """One row for a Curve pool, which has any number of coins and no single price."""
    coins = pool.get("coins") or []
    fee = pool.get("fee") or {}
    empty = _has_no_liquidity(pool)
    pair = pool.get("pair") or {}
    return {"protocol": pool.get("protocol"), "pair": "/".join(c.get("symbol") or "?" for c in coins),
            "name": pool.get("name"), "pool_type": pool.get("pool_type"),
            "fee_pct": fee.get("pct"), "fee_dynamic": fee.get("dynamic"),
            "market_price": False if empty else None,
            "note": "no liquidity: the pool's price is not a market price" if empty else None,
            "virtual_price": (pool.get("virtual_price") or {}).get("value"), "price_oracle": _coin_prices(pool),
            "coins": "; ".join(f"{c.get('symbol')} {(c.get('balance') or {}).get('amount')}" for c in coins),
            "coin_addresses": ",".join(str(c.get("address")) for c in coins),
            "coin_balances_raw": ",".join(str((c.get("balance") or {}).get("raw")) for c in coins),
            "underlying": pair.get("underlying"), "via": pool.get("via"), "id": pool.get("id")}


def _pool_row(pool, detail=False):
    if "coins" in pool:
        return _curve_row(pool)
    t0, t1 = pool.get("token0") or {}, pool.get("token1") or {}
    fee = pool.get("fee_pips")
    row = {"protocol": pool.get("protocol"), "pair": _pair(t0, t1),
           "fee_pct": None if fee is None else fee / 10000}
    _price_columns(row, pool, _has_no_liquidity(pool))
    row["liquidity"] = pool.get("liquidity")
    _amount(row, "balance0", pool.get("balance0"), usd=False)
    _amount(row, "balance1", pool.get("balance1"), usd=False)
    row.update({"symbol0": t0.get("symbol"), "symbol1": t1.get("symbol"), "id": pool.get("id"),
                "token0": t0.get("address"), "token1": t1.get("address")})
    v4 = pool.get("v4") or {}
    if v4:
        row["hook"] = (v4.get("pool_key") or {}).get("hooks")
    if detail:
        row.update({"tick": pool.get("tick"), "tick_spacing": pool.get("tick_spacing"),
                    "sqrt_price_x96": pool.get("sqrt_price_x96"), "decimals0": t0.get("decimals"),
                    "decimals1": t1.get("decimals")})
        _amount(row, "reserve0", pool.get("reserve0"), usd=False)
        _amount(row, "reserve1", pool.get("reserve1"), usd=False)
        row["lp_total_supply"] = pool.get("lp_total_supply")
        cut = pool.get("protocol_fee") or {}
        _amount(row, "protocol_fee_accrued0", cut.get("accrued0"), usd=False)
        _amount(row, "protocol_fee_accrued1", cut.get("accrued1"), usd=False)
        if v4:
            row.update({"pool_manager": v4.get("pool_manager"), "dynamic_fee": v4.get("dynamic_fee"),
                        "warnings": _text(v4.get("warnings"))})
    return row


def _coin_row(coin):
    row = {"index": coin.get("index"), "symbol": coin.get("symbol")}
    _amount(row, "balance", coin.get("balance"), usd=False)
    row.update({"decimals": coin.get("decimals"), "native": coin.get("native"), "address": coin.get("address")})
    return row


def _skipped(items):
    """The pools the server could not read."""
    if not items:
        return None
    first = "; ".join(f"{i.get('id')}: {_clean(i.get('msg') or i.get('error'))[:120]}" for i in items[:3])
    return first + (f"; and {len(items) - 3} more" if len(items) > 3 else "")


def cmd_pools(args, opts):
    token_a, token_b = _address(args[0], "token_a address"), _address(args[1], "token_b address")
    protocol = _arg(args, 2)
    limit, offset = opts.get("limit"), opts.get("offset")
    if offset and protocol in ("uniswap_v2", "uniswap_v3", "curve"):
        raise Failure("--offset pages Uniswap v4 pools only", "bad_args")
    body = _chain_get(opts, "pools", HEAVY_TIMEOUT_S, token_a=token_a, token_b=token_b, protocol=protocol,
                      limit=_uint(limit, "limit") if limit else None,
                      offset=_uint(offset, "offset") if offset else None)
    data = body["data"]
    v4 = data.get("v4") or {}
    note = v4.get("note")
    rows = [_pool_row(p) for p in data.get("pools", [])]
    # Curve's count of pools sits under "curve" in the mixed list and at the top with protocol=curve.
    curve = data.get("curve") or (data if protocol == "curve" else {})
    failed = "; ".join(f"{e.get('protocol')}: {_clean(e.get('msg') or e.get('error'))[:200]}"
                       for e in data.get("errors") or []) or None
    if not rows:
        if failed:
            raise Failure(f"No pools returned, and not every protocol could be asked - {failed}", "upstream_down")
        if v4.get("total") and (v4.get("offset") or 0) >= v4["total"]:
            raise Failure(f"--offset={v4['offset']} is past the last Uniswap v4 pool: the pair has {v4['total']}",
                          "bad_args")
        raise Failure("No pools found for this pair" + (f" ({_clean(note)})" if note else ""), "no_data")
    total = curve.get("total")
    returned = sum(1 for p in data.get("pools", []) if p.get("protocol") == "curve")
    following = (v4.get("offset") or 0) + (v4.get("returned") or 0)
    more = bool(v4.get("returned")) and following < (v4.get("total") or 0)
    return _result(body, rows, search_note=note, failed=failed, curve_total=total,
                   curve_returned=None if total is None else returned,
                   curve_skipped=_skipped(curve.get("skipped")),
                   next=following if more else None,
                   **{f"v4_{k}": v4.get(k) for k in ("total", "offset", "limit", "returned", "empty", "complete")})


def cmd_curve_pools(args, opts):
    params = _page_args(args)
    body = _chain_get(opts, "curve/pools", HEAVY_TIMEOUT_S, **params)
    d = body["data"]
    rows = [_curve_row(p) for p in d.get("pools") or []]
    total, offset, skipped = d.get("total"), d.get("offset") or 0, d.get("skipped") or []
    following = offset + len(rows) + len(skipped)
    more = total is not None and following > offset and following < total
    return _result(body, rows, total=total, offset=offset, skipped=_skipped(skipped),
                   next=following if more else None)


def cmd_pool(args, opts):
    body = _chain_get(opts, f"pools/{_pool_id(args[0])}", HEAVY_TIMEOUT_S)
    d = body["data"]
    if "coins" in d:
        row = _curve_row(d)
        row.update({"a": d.get("a"), "gamma": d.get("gamma"), "d": d.get("d"), "is_meta": d.get("is_meta"),
                    "base_pool": d.get("base_pool"), "lp_token": d.get("lp_token"),
                    "lp_total_supply": d.get("lp_total_supply")})
        return _result(body, {"pool": [row], "coins": [_coin_row(c) for c in d["coins"]]})
    return _result(body, [_pool_row(d, detail=True)])


def _range_row(item):
    row = {k: item.get(k) for k in ("price_lower", "price_upper", "tick_lower", "tick_upper")}
    if "liquidity" in item:
        row["liquidity"] = item["liquidity"]
    _amount(row, "amount0", item.get("amount0"), usd=False)
    _amount(row, "amount1", item.get("amount1"), usd=False)
    return row


def _quote_row(q, token_in, token_out):
    row = {"token_in": _symbol(token_in), "token_out": _symbol(token_out)}
    _amount(row, "amount_in", q.get("amount_in"), usd=False)
    _amount(row, "amount_out", q.get("amount_out"), usd=False)
    _amount(row, "fee", q.get("fee"), usd=False)
    row.update({"execution_price": q.get("execution_price"), "price_impact_pct": q.get("price_impact_pct")})
    return row


def _quote_error(q):
    return _text([e for e in (q.get("error"), q.get("error_detail")) if e])


def _curve_liquidity(body, d):
    """A Curve map: what the pool holds, and what selling a share of one coin's balance costs."""
    composition = []
    for part in d.get("composition") or []:
        row = _coin_row(part)
        row.update({"value": part.get("value"), "value_unit": d.get("value_unit"),
                    "share_pct": part.get("share_pct"), "deviation_pct": part.get("deviation_pct"),
                    "valuation": part.get("valuation")})
        composition.append(row)
    slip = d.get("slippage") or {}
    sizes = slip.get("sizes_pct") or []
    slippage = []
    for i, q in enumerate(slip.get("quotes") or []):
        row = {"size_pct": sizes[i] if i < len(sizes) else None}
        row.update(_quote_row(q, slip.get("token_in"), slip.get("token_out")))
        row["error"] = _quote_error(q)
        slippage.append(row)
    out = _result(body, {"composition": composition, "slippage": slippage}, protocol=d.get("protocol"),
                  model=d.get("model"), pool_id=d.get("id"), pool_type=d.get("pool_type"))
    fee = slip.get("fee") or {}
    # Kept when null: unknown is an answer here.
    out.update({"fee_pct": fee.get("pct"), "fee_dynamic": fee.get("dynamic"), "mid_price": slip.get("mid_price"),
                "reference_price": slip.get("reference_price"), "underlying": slip.get("underlying"),
                "total_value": d.get("total_value"), "value_unit": d.get("value_unit"),
                "balanced_share_pct": d.get("balanced_share_pct"), "imbalance_pct": d.get("imbalance_pct")})
    return out


def cmd_liquidity(args, opts):
    pool = _pool_id(args[0])
    range_pct, bins = _arg(args, 1), _arg(args, 2)
    if range_pct is not None and range_pct != "full":
        try:
            valid = 0.01 <= float(range_pct) <= 99.99
        except ValueError:
            valid = False
        if not valid:
            raise Failure("Invalid range_pct: expected 0.01..99.99 or full", "bad_args")
    if bins is not None and int(_uint(bins, "bins")) > 1000:
        raise Failure("Invalid bins: expected 0..1000", "bad_args")
    curve_only = {name: _address(opts[name], f"{name} address")
                  for name in ("token_in", "token_out") if opts.get(name)}
    if opts.get("sizes_pct"):
        curve_only["sizes_pct"] = opts["sizes_pct"]
    body = _chain_get(opts, f"pools/{pool}/liquidity", HEAVY_TIMEOUT_S, range_pct=range_pct, bins=bins,
                      **curve_only)
    d = body["data"]
    if d.get("model") == "curve_composition":
        return _curve_liquidity(body, d)
    if curve_only:
        raise Failure("--token_in, --token_out and --sizes_pct apply to Curve pools only; a Uniswap pool "
                      "takes range_pct and bins", "bad_args")
    t0, t1 = d.get("token0"), d.get("token1")
    fee, span = d.get("fee_pips"), d.get("range") or {}
    empty = d.get("liquidity") == "0"
    summary = {"protocol": d.get("protocol"), "pair": _pair(t0, t1),
               "fee_pct": None if fee is None else fee / 10000, "model": d.get("model")}
    _price_columns(summary, d, empty)
    summary.update({"liquidity": d.get("liquidity"), "tick": d.get("tick"), "range_pct": span.get("pct"),
                    "price_lower": span.get("price_lower"), "price_upper": span.get("price_upper"),
                    "initialized_ticks": d.get("initialized_ticks")})
    _amount(summary, "total0", d.get("total0"), usd=False)
    _amount(summary, "total1", d.get("total1"), usd=False)
    for i in (0, 1):
        balance = d.get(f"balance{i}") or {}
        _amount(summary, f"balance{i}", balance.get("balance"), usd=False)
        _amount(summary, f"protocol_fees{i}", balance.get("protocol_fees"), usd=False)
        summary[f"unattributed{i}_raw"] = balance.get("unattributed_raw")
    summary.update({"id": d.get("id"), "token0": (t0 or {}).get("address"), "token1": (t1 or {}).get("address")})
    tables = {"summary": [summary]}
    depth = []
    for level in d.get("depth") or []:
        row = {"price_move_pct": level.get("pct")}
        _amount(row, "amount0_above", level.get("amount0"), usd=False)
        _amount(row, "amount1_below", level.get("amount1"), usd=False)
        depth.append(row)
    tables["depth"] = depth
    # The raw segments can run to thousands of rows: they are listed only when no bins were made.
    if d.get("bins"):
        tables["bins"] = [_range_row(b) for b in d["bins"]]
    else:
        tables["segments"] = [_range_row(s) for s in d.get("segments") or []]
    return _result(body, tables)


def cmd_quotes(args, opts):
    pool, token_in = _pool_id(args[0]), _address(args[1], "token_in address")
    amounts = [a.strip() for arg in args[2:] for a in arg.split(",") if a.strip()]
    if not amounts or not all(_UINT.match(a) for a in amounts):
        raise Failure("Invalid amounts: give integers in the token's smallest unit, comma-separated", "bad_args")
    token_out = _address(opts["token_out"], "token_out address") if opts.get("token_out") else None
    body = _chain_get(opts, f"pools/{pool}/quotes", HEAVY_TIMEOUT_S, token_in=token_in, token_out=token_out,
                      amounts=",".join(amounts))
    d = body["data"]
    curve = d.get("protocol") == "curve"
    # A two-token pool ignores token_out, so a wrong one must not pass unnoticed.
    if token_out and not curve and (d.get("token_out") or {}).get("address", "").lower() != token_out.lower():
        raise Failure("token_out is not the other token of this pool", "bad_args")
    rows = []
    for q in d.get("quotes") or []:
        row = _quote_row(q, d.get("token_in"), d.get("token_out"))
        if not curve:
            row.update({"gas_estimate": fc.number(q.get("gas_estimate")),
                        "initialized_ticks_crossed": q.get("initialized_ticks_crossed")})
        row["error"] = _quote_error(q)
        rows.append(row)
    fee = d.get("fee_pips")
    fee_pct = (d.get("fee") or {}).get("pct") if curve else None if fee is None else fee / 10000
    tradable = any(r["amount_out_raw"] not in (None, "0") for r in rows)
    out = _result(body, rows, protocol=d.get("protocol"), pool_id=d.get("id"),
                  note=None if tradable else "nothing could be quoted: mid_price is withheld, it may not be "
                                             "a market price")
    # Kept when null: unknown is an answer here.
    out.update({"fee_pct": fee_pct, "mid_price": d.get("mid_price") if tradable else None})
    if curve:
        out.update({"fee_dynamic": (d.get("fee") or {}).get("dynamic"),
                    "reference_price": d.get("reference_price"), "underlying": d.get("underlying")})
    return out


def _reserve_row(r, base_is_usd):
    price = (r.get("price") or {}).get("value")
    supply, borrow = r.get("supply") or {}, r.get("borrow") or {}
    row = {"symbol": r.get("symbol"), "name": r.get("name"),
           "supply_apy_pct": _pct(supply.get("apy")), "borrow_apy_pct": _pct(borrow.get("apy")),
           "supply_apr_pct": _pct(supply.get("apr")), "borrow_apr_pct": _pct(borrow.get("apr")),
           "utilisation_pct": _pct((r.get("utilisation") or {}).get("value")),
           ("price_usd" if base_is_usd else "price_base"): price}
    _amount(row, "supplied", r.get("total_supplied"))
    _amount(row, "borrowed", r.get("total_borrowed"))
    _amount(row, "available", r.get("available_liquidity"))
    _amount(row, "deficit", r.get("deficit"))
    for side in ("supply", "borrow"):
        cap = r.get(f"{side}_cap") or {}
        row[f"{side}_cap"] = fc.number(cap.get("tokens"))  # 0 = no cap
        row[f"{side}_cap_used_pct"] = _pct(cap.get("used"))
    bonus = _bps(r.get("liquidation_bonus_bps"))
    row.update({"ltv_pct": _bps(r.get("ltv_bps")),
                "liquidation_threshold_pct": _bps(r.get("liquidation_threshold_bps")),
                "liquidation_bonus_pct": None if bonus is None else (bonus - 100 if bonus else 0.0),
                "reserve_factor_pct": _bps(r.get("reserve_factor_bps"))})
    row.update(r.get("flags") or {})
    row.update({"errors": _text(r.get("errors")), "asset": r.get("asset"), "decimals": r.get("decimals"),
                "a_token": r.get("a_token"), "variable_debt_token": r.get("variable_debt_token")})
    return row


def cmd_aave_reserves(args, opts):
    asset = _arg(args, 0)
    path = "lending/aave-v3/reserves" + (f"/{_address(asset, 'asset address')}" if asset else "")
    body = _chain_get(opts, path, HEAVY_TIMEOUT_S)
    d = body["data"]
    base_is_usd = (d.get("market") or {}).get("base_is_usd", True)
    reserves = [d["reserve"]] if asset else d.get("reserves") or []
    rows = [_reserve_row(r, base_is_usd) for r in reserves]
    curve = d.get("rate_curve") or {}
    for row in rows:
        for key, value in curve.items():
            row[f"{key}_pct"] = _pct((value or {}).get("value"))
    return _result(body, rows, pool=(d.get("market") or {}).get("pool"))


def cmd_aave_v4_reserves(args, opts):
    body = _chain_get(opts, "lending/aave-v4/reserves", HEAVY_TIMEOUT_S)
    rows = []
    for spoke in body["data"]["spokes"]:
        for r in spoke.get("reserves") or []:
            row = {"spoke_name": spoke.get("name"), "spoke": spoke.get("spoke"), "symbol": r.get("symbol"),
                   "asset": r.get("underlying"), "price_usd": (r.get("price") or {}).get("value"),
                   "borrow_apy_pct": _pct((r.get("borrow") or {}).get("apy")),
                   "collateral_factor_pct": _bps((r.get("config") or {}).get("collateral_factor_bps")),
                   "borrowable": r.get("borrowable"), "paused": r.get("paused"), "frozen": r.get("frozen")}
            _amount(row, "supplied", r.get("supplied"))
            _amount(row, "borrowed", r.get("debt"))
            rows.append(row)
    return _result(body, rows)


def _market_row(m):
    state = m.get("state") or {}
    rates = m.get("rates") or {}
    loan, collateral = m.get("loan_token"), m.get("collateral_token")
    row = {"pair": _pair(collateral, loan) if collateral else f"idle/{_symbol(loan) or '?'}",
           "collateral": _symbol(collateral), "loan": _symbol(loan), "lltv_pct": _pct(m.get("lltv_value")),
           "supply_apy_pct": _pct(rates.get("supply_apy")), "borrow_apy_pct": _pct(rates.get("borrow_apy")),
           "utilisation_pct": _pct(rates.get("utilisation"))}
    _amount(row, "supplied", state.get("total_supply_assets"))
    _amount(row, "borrowed", state.get("total_borrow_assets"))
    _amount(row, "available", state.get("available_liquidity"))
    row.update({"oracle_price": (m.get("oracle") or {}).get("value"), "fee_pct": _pct(state.get("fee_value")),
                "loan_price_usd": m.get("loan_price_usd"),
                "collateral_price_usd": m.get("collateral_price_usd"),
                "listed": m.get("listed"), "idle": m.get("idle"), "abandoned": m.get("abandoned"),
                "warnings": _text(m.get("warnings")), "errors": _text(m.get("errors")),
                "market_id": m.get("id"), "loan_token": (loan or {}).get("address"),
                "collateral_token": (collateral or {}).get("address"),
                "oracle": (m.get("oracle") or {}).get("address"), "irm": m.get("irm"),
                "lltv_raw": m.get("lltv")})
    return row


def _paged(body, d, rows):
    total, offset = d.get("total"), d.get("offset") or 0
    source = d.get("source") or {}
    following = offset + len(rows)
    more = total is not None and bool(rows) and following < total
    note = None
    if source.get("unfiltered"):
        note = ("UNFILTERED list: the server has no Morpho list of listed and unlisted markets, so this is every "
                f"market of its on-chain index up to block {source.get('index_block')}, including test, broken and "
                "scam markets; --listed has no effect and `listed` is unknown")
    return _result(body, rows, total=total, offset=offset, ranked_by=d.get("ranked_by"),
                   list_time=fc.epoch_iso(source.get("fetched_at")), list_stale=source.get("stale"),
                   unfiltered=True if note else None, note=note,
                   next=following if more else None)


def _page_args(args):
    limit, offset = _arg(args, 0), _arg(args, 1)
    return {"limit": _uint(limit, "limit") if limit else None,
            "offset": _uint(offset, "offset") if offset else None}


def cmd_morpho_markets(args, opts):
    params = _page_args(args)
    for name in ("loan", "collateral"):
        if opts.get(name):
            params[name] = _address(opts[name], f"{name} token address")
    listed = opts.get("listed")
    if listed:
        if listed.lower() not in ("true", "false"):
            raise Failure("Invalid --listed: expected true or false", "bad_args")
        params["listed"] = listed.lower()
    body = _chain_get(opts, "lending/morpho/markets", HEAVY_TIMEOUT_S, **params)
    d = body["data"]
    return _paged(body, d, [_market_row(m) for m in d.get("markets") or []])


def cmd_morpho_market(args, opts):
    if not _HASH.match(args[0]):
        raise Failure("Invalid market id: expected 0x followed by 64 hex characters", "bad_args")
    body = _chain_get(opts, f"lending/morpho/markets/{args[0]}", HEAVY_TIMEOUT_S)
    return _result(body, [_market_row(body["data"])])


def _vault_row(v):
    asset = v.get("asset") or {}
    row = {"name": v.get("name"), "symbol": v.get("symbol"), "version": v.get("version"),
           "asset": asset.get("symbol"), "apy_pct": _pct(v.get("apy")), "net_apy_pct": _pct(v.get("net_apy")),
           "fee_pct": _pct(v.get("fee_value"))}
    _amount(row, "total_assets", v.get("total_assets"))
    return row


def cmd_morpho_vaults(args, opts):
    params = _page_args(args)
    if opts.get("asset"):
        params["asset"] = _address(opts["asset"], "asset address")
    body = _chain_get(opts, "lending/morpho/vaults", HEAVY_TIMEOUT_S, **params)
    d = body["data"]
    rows = []
    for v in d.get("vaults") or []:
        row = _vault_row(v)
        row.update({"markets": v.get("markets"), "adapters": v.get("adapters"),
                    "warnings": _text(v.get("warnings")), "errors": _text(v.get("errors")),
                    "address": v.get("address"), "asset_address": (v.get("asset") or {}).get("address")})
        rows.append(row)
    return _paged(body, d, rows)


def _allocation_row(a, adapter):
    row = {"adapter": adapter, "market_id": a.get("market_id"), "collateral": _symbol(a.get("collateral_token")),
           "idle": a.get("idle"), "lltv_pct": _pct(a.get("lltv")), "share_pct": _pct(a.get("share")),
           "market_supply_apy_pct": _pct(a.get("market_supply_apy"))}
    _amount(row, "supplied", a.get("supplied"))
    row.update({"cap": a.get("cap_value"), "cap_raw": a.get("cap"), "enabled": a.get("enabled"),
                "in_supply_queue": a.get("in_supply_queue"), "in_withdraw_queue": a.get("in_withdraw_queue"),
                "supply_shares": a.get("supply_shares"), "warnings": _text(a.get("market_warnings"))})
    return row


def cmd_morpho_vault(args, opts):
    body = _chain_get(opts, f"lending/morpho/vaults/{_address(args[0], 'vault address')}", HEAVY_TIMEOUT_S)
    v = body["data"]
    vault = _vault_row(v)
    _amount(vault, "idle_assets", v.get("idle_assets"))
    vault.update({"management_fee_pct": _pct(v.get("management_fee_value")), "max_apy_pct": _pct(v.get("max_apy")),
                  "listed": v.get("listed"), "total_supply_shares": v.get("total_supply"),
                  "warnings": _text(v.get("warnings")), "errors": _text(v.get("errors")),
                  "address": v.get("address"), "asset_address": (v.get("asset") or {}).get("address"),
                  "fee_recipient": v.get("fee_recipient")})
    adapters, allocation = [], [_allocation_row(a, None) for a in v.get("allocation") or []]
    for a in v.get("adapters") or []:
        row = {"kind": a.get("kind"), "share_pct": _pct(a.get("share")), "apy_pct": _pct(a.get("apy"))}
        _amount(row, "assets", a.get("assets"))
        row.update({"address": a.get("address"), "vault_v1": a.get("vault_v1"), "note": a.get("note")})
        adapters.append(row)
        allocation += [_allocation_row(m, a.get("address")) for m in a.get("allocation") or []]
    return _result(body, {"vault": [vault], "adapters": adapters, "allocation": allocation})


def _aave_tables(data, tables):
    account = data.get("account") or {}
    check = data.get("health_factor_check") or {}
    row = {"health_factor": (account.get("health_factor") or {}).get("value"),
           "total_collateral_usd": (account.get("total_collateral") or {}).get("usd"),
           "total_debt_usd": (account.get("total_debt") or {}).get("usd"),
           "available_borrows_usd": (account.get("available_borrows") or {}).get("usd"),
           "ltv_pct": _bps(account.get("ltv_bps")),
           "liquidation_threshold_pct": _bps(account.get("current_liquidation_threshold_bps")),
           "emode": data.get("emode"),
           "health_factor_raw": (account.get("health_factor") or {}).get("raw"),
           "health_factor_verified": check.get("matches")}
    if isinstance(row["emode"], dict):
        row["emode"] = row["emode"].get("label") or row["emode"].get("id")
    tables["aave_account"] = [row]
    supplies, borrows = [], []
    for r in data.get("reserves") or []:
        for out, key, name, side in ((supplies, "supplied", "supplied", "supply"),
                                     (borrows, "variable_debt", "borrowed", "borrow")):
            amount = r.get(key)
            if amount is not None and amount.get("raw") == "0":
                continue
            row = {"symbol": r.get("symbol")}
            _amount(row, name, amount)
            row.update({"apy_pct": _pct((r.get(side) or {}).get("apy")),
                        "price_usd": (r.get("price") or {}).get("value")})
            if side == "supply":
                row.update({"collateral": r.get("collateral"),
                            "liquidation_threshold_pct": _bps(r.get("liquidation_threshold_bps"))})
            row.update({"errors": _text(r.get("errors")), "asset": r.get("asset")})
            out.append(row)
    tables["aave_supplies"], tables["aave_borrows"] = supplies, borrows
    return len(supplies) + len(borrows)


def _morpho_tables(data, tables):
    markets, vaults = [], []
    for m in data.get("markets") or []:
        loan, collateral = m.get("loan_token"), m.get("collateral_token")
        row = {"pair": _pair(collateral, loan) if collateral else f"idle/{_symbol(loan) or '?'}",
               "health_factor": m.get("health_factor_value"), "healthy": m.get("healthy"),
               "ltv_pct": _pct(m.get("ltv")), "lltv_pct": _pct(m.get("lltv"))}
        _amount(row, "supplied", m.get("supplied"))
        _amount(row, "borrowed", m.get("borrowed"))
        _amount(row, "collateral", m.get("collateral"))
        _amount(row, "max_borrow", m.get("max_borrow"))
        row.update({"oracle_price": (m.get("oracle_price") or {}).get("value"),
                    "liquidation_price": (m.get("liquidation_price") or {}).get("value"),
                    "listed": m.get("listed"), "warnings": _text(m.get("warnings")),
                    "errors": _text(m.get("errors")), "market_id": m.get("market_id"),
                    "supply_shares": m.get("supply_shares"), "borrow_shares": m.get("borrow_shares"),
                    "health_factor_raw": m.get("health_factor"),
                    "loan_token": (loan or {}).get("address"),
                    "collateral_token": (collateral or {}).get("address")})
        markets.append(row)
    for v in data.get("vaults") or []:
        asset = v.get("asset") or {}
        row = {"asset": asset.get("symbol"), "version": v.get("version")}
        _amount(row, "assets", v.get("assets"))
        row.update({"shares": v.get("shares"), "errors": _text(v.get("errors")), "vault": v.get("vault"),
                    "asset_address": asset.get("address")})
        vaults.append(row)
    tables["morpho_markets"], tables["morpho_vaults"] = markets, vaults
    return len(markets) + len(vaults)


def _searched_note(data):
    """What was looked through: an empty result is only empty within these."""
    searched = data.get("searched") or {}
    parts = []
    for kind in ("markets", "vaults"):
        s = searched.get(kind) or {}
        if s:
            stale = ", list is stale" if s.get("stale") else ""
            missing = f", {len(s['not_found'])} not found" if s.get("not_found") else ""
            note = f", {_clean(s['note'])}" if s.get("note") else ""
            parts.append(f"{s.get('count')} {s.get('set')} {kind}{missing}{stale}{note}")
    return "; ".join(parts) or None


def cmd_positions(args, opts):
    wallet = _address(args[0], "wallet address")
    body = _chain_get(opts, f"wallets/{wallet}/positions", HEAVY_TIMEOUT_S, protocols=_arg(args, 1))
    status, tables, failures, searched = [], {}, [], None
    for section in body["data"].get("protocols") or []:
        name, data, error = section.get("protocol"), section.get("data"), section.get("error")
        row = {"protocol": name, "ok": error is None and data is not None, "positions": None, "error": None}
        if not row["ok"]:
            row["error"] = _clean((error or {}).get("msg") or "no data")
            failures.append(f"{name}: {row['error']}")
        elif name == "aave-v3":
            row["positions"] = _aave_tables(data, tables)
        elif name == "morpho":
            row["positions"] = _morpho_tables(data, tables)
            searched = _searched_note(data)
        else:
            row["error"] = "this connector does not show this protocol yet"
        status.append(row)
    if failures and len(failures) == len(status):
        raise Failure("Every protocol failed - " + "; ".join(failures), "upstream_down")
    return _result(body, {"protocols": status, **tables}, wallet=body["data"].get("wallet"),
                   morpho_searched=searched,
                   failed="; ".join(failures) or None)


def _when(value, what):
    """Unix seconds from unix seconds or an ISO date or date-time, taken as UTC."""
    if not value:
        return None
    if _UINT.match(value):
        return value
    try:
        at = datetime.fromisoformat(value[:-1] + "+00:00" if value.endswith(("Z", "z")) else value)
        seconds = int((at if at.tzinfo else at.replace(tzinfo=timezone.utc)).timestamp())
    except (ValueError, OverflowError):
        seconds = -1
    if seconds < 0:
        raise Failure(f"Invalid --{what}: expected unix seconds or a date like 2026-01-31 or 2026-01-31T12:00Z",
                      "bad_args")
    return str(seconds)


def _history(opts, path):
    interval = opts.get("interval") or None
    if interval not in (None, "1h", "1d"):
        raise Failure("Invalid --interval: expected 1h or 1d", "bad_args")
    return _job_get(opts, path, interval=interval,
                    **{"from": _when(opts.get("from"), "from"), "to": _when(opts.get("to"), "to")})


def _point_row(point, columns, tail=True):
    row = {"time": fc.epoch_iso(point.get("ts")), "ts": point.get("ts"), **columns}
    if tail:
        row.update({k: point.get(k) for k in ("partial", "finalized", "from_block", "to_block")})
    return row


def _pool_point(point):
    price, state = point.get("price") or {}, point.get("state") or {}
    row = {k: price.get(k) for k in ("open", "high", "low", "close")}
    row["swaps"] = point.get("swaps")
    for name in ("volume0", "volume1", "fees0", "fees1"):
        _amount(row, name, point.get(name), usd=False)
    # The price of a pool without liquidity is a leftover that nobody can trade at.
    row["end_price"] = None if state.get("liquidity") == "0" else state.get("price")
    row["liquidity"], row["tick"] = state.get("liquidity"), state.get("tick")
    for name in ("balance0", "balance1", "reserve0", "reserve1"):
        _amount(row, name, state.get(name), usd=False)
    return _point_row(point, row)


def _lending_point(point, price_column):
    state = point.get("state") or {}
    row = {"supply_apy_pct": _pct(state.get("supply_apy")), "borrow_apy_pct": _pct(state.get("borrow_apy")),
           "utilisation_pct": _pct(state.get("utilisation"))}
    for name, aave, morpho in (("supplied", "total_supplied", "total_supply_assets"),
                               ("borrowed", "total_borrowed", "total_borrow_assets"),
                               ("available", "available_liquidity", "available_liquidity")):
        _amount(row, name, state.get(aave if price_column else morpho))
    if price_column:
        row[price_column] = state.get("price")
        for key in ("supply_rate_ray", "borrow_rate_ray", "liquidity_index", "variable_borrow_index"):
            row[key] = state.get(key)
    else:
        for key in ("oracle_price", "oracle_price_raw", "total_supply_shares", "total_borrow_shares"):
            row[key] = state.get(key)
    return _point_row(point, row)


def _history_result(body, rows, **extra):
    d = body["data"]
    notes = [_clean(n) for n in d.get("notes") or []]
    if rows and d.get("state_complete") and not any(p.get("state") for p in d.get("points") or []):
        notes.append("no state anywhere in this window: the pool or market did not exist yet, or the id is not one")
    return _result(body, rows, interval=d.get("interval"), from_time=fc.epoch_iso(d.get("from")),
                   to_time=fc.epoch_iso(d.get("to")), state_complete=d.get("state_complete"), notes=_text(notes),
                   **extra)


def cmd_pool_history(args, opts):
    body = _history(opts, f"pools/{_pool_id(args[0])}/history")
    d = body["data"]
    t0, t1 = d.get("token0") or {}, d.get("token1") or {}
    fee = d.get("fee_pips")
    dynamic = fee == _DYNAMIC_FEE
    return _history_result(body, [_pool_point(p) for p in d.get("points") or []], protocol=d.get("protocol"),
                           pool_id=d.get("id"), pair=_pair(t0, t1), symbol0=t0.get("symbol"),
                           symbol1=t1.get("symbol"), fee_pct=None if fee is None or dynamic else fee / 10000,
                           fee_dynamic=True if dynamic else None,
                           price_unit=f"{t1.get('symbol') or 'token1'} per {t0.get('symbol') or 'token0'} "
                                      "(token1 per token0): open, high, low, close, end_price")


def cmd_aave_history(args, opts):
    body = _history(opts, f"lending/aave-v3/reserves/{_address(args[0], 'asset address')}/history")
    d = body["data"]
    asset, points = d.get("asset") or {}, d.get("points") or []
    # The server prices in the market's base currency, and gives USD amounts only when that is USD.
    in_usd = any(((p.get("state") or {}).get("total_supplied") or {}).get("usd") is not None for p in points)
    column = "price_usd" if in_usd else "price_base"
    return _history_result(body, [_lending_point(p, column) for p in points], protocol=d.get("protocol"),
                           symbol=asset.get("symbol"), asset=asset.get("address"))


def cmd_morpho_history(args, opts):
    if not _HASH.match(args[0]):
        raise Failure("Invalid market id: expected 0x followed by 64 hex characters", "bad_args")
    body = _history(opts, f"lending/morpho/markets/{args[0]}/history")
    d = body["data"]
    return _history_result(body, [_lending_point(p, None) for p in d.get("points") or []],
                           protocol=d.get("protocol"), market_id=d.get("market"),
                           price_unit="oracle_price: loan tokens per 1 collateral token")


def _check_built(opts, protocol):
    """A borrowers call on a server without the index, or with a build that stopped early, starts or
    resumes that build: only with --build=yes."""
    if opts.get("build") == "yes":
        return
    name = _BORROWER_INDEX[protocol]
    listing = _get(f"{opts['chain']}/indexes").get("indexes") or []
    index = next((i for i in listing if i.get("index") == name), None)
    if index is None:
        return
    state = "is not built"
    if index.get("checkpoint_block") is not None:
        head = _get(f"{opts['chain']}/head").get("data") or {}
        last = (head.get("finalized") or head).get("number")
        total = (last or 0) - (index.get("start_block") or 0) + 1
        covered = index.get("blocks_covered") or 0
        # Catching up on the last tenth of the history is an ordinary refresh, anything more is building.
        if total <= 0 or covered * 10 >= total * 9:
            return
        state = f"covers only {covered * 100 // total}% of the protocol's history"
    job = index.get("job")
    running = f" Server job {job.get('id')} is building it now ({_progress(job)})." if job else ""
    raise Failure(f"The server's {name} index {state}.{running} Listing borrowers would start a job that reads the "
                  "rest of that history. On Ethereum all of it takes about 10 minutes on your own archive node, hours "
                  "and tens of thousands of requests on public nodes; other chains can take longer. Repeat the call "
                  "with --build=yes to allow it.", "no_data")


def _borrower_row(b, morpho, unit):
    row = {"user": b.get("user")}
    if b.get("spoke"):
        row.update({"spoke_name": b.get("spoke_name"), "spoke": b.get("spoke")})
    if not morpho:
        row.update({"health_factor": b.get("hf"), "bad_debt": b.get("bad_debt"),
                    f"debt{unit}": b.get("debt_value"), f"collateral{unit}": b.get("collateral_value"),
                    "debt_base_raw": b.get("debt"), "collateral_base_raw": b.get("collateral"),
                    "health_factor_raw": b.get("health_factor")})
        return row
    loan, collateral = b.get("loan_token"), b.get("collateral_token")
    row.update({"pair": _pair(collateral, loan), "health_factor": b.get("hf"), "bad_debt": b.get("bad_debt"),
                "abandoned_market": b.get("abandoned_market"), "debt_usd": b.get("debt_usd"),
                "debt": b.get("debt_value"), "loan": _symbol(loan), "collateral": b.get("collateral_value"),
                "collateral_symbol": _symbol(collateral), "lltv_pct": _pct(b.get("lltv_value")),
                "utilisation_pct": _pct(b.get("market_utilisation")),
                "market_last_update": fc.epoch_iso(b.get("market_last_update")), "market_id": b.get("market"),
                "loan_token": (loan or {}).get("address"), "collateral_token": (collateral or {}).get("address"),
                "debt_raw": b.get("debt"), "collateral_raw": b.get("collateral"),
                "health_factor_raw": b.get("health_factor"), "lltv_raw": b.get("lltv")})
    return row


def _left_out(cut):
    """What the server's filters removed from a ranking, in words."""
    parts = []
    if cut.get("excluded"):
        if cut.get("min_debt") is not None:
            least = f"{cut['min_debt']:g} {'USD' if cut.get('unit') == 'usd' else 'of the loan token'}"
        else:
            least = f"{cut.get('min_debt_usd')} USD"
            if cut.get("min_debt_unpriced") is not None:
                least += f" (or {cut['min_debt_unpriced']} of an unpriced loan token)"
        how = " by default; --min_debt=0 lists them" if cut.get("default") else ""
        parts.append(f"{cut['excluded']} debtors under {least}{how}")
    if cut.get("excluded_unpriced"):
        parts.append(f"{cut['excluded_unpriced']} whose debt has no USD price")
    if cut.get("excluded_abandoned"):
        parts.append(f"{cut['excluded_abandoned']} in abandoned markets (--abandoned=include lists them)")
    if cut.get("excluded_bad_debt"):
        parts.append(f"{cut['excluded_bad_debt']} with bad debt")
    return "left out: " + "; ".join(parts) if parts else None


def _live_note(live):
    """The audit of a live answer, in words."""
    audit = live.get("audit") or {}
    return (f"live: {audit.get('checked')} accounts checked against the contracts, "
            f"{len(audit.get('mismatches') or [])} mismatches ({audit.get('mismatches_total')} since the snapshot at block "
            f"{live.get('snapshot_block')})")


def cmd_borrowers(args, opts):
    protocol = args[0]
    if protocol not in _BORROWER_INDEX:
        raise Failure("Invalid protocol: expected aave-v3, aave-v4 or morpho", "bad_args")
    limit = _arg(args, 1)
    params = {"limit": _uint(limit, "limit") if limit else None}
    for name, choices in (("sort", ("hf", "debt", "debt_usd")), ("bad_debt", ("include", "exclude")),
                          ("abandoned", ("include", "exclude")), ("build", ("yes", "no")),
                          ("live", ("yes", "no"))):
        if opts.get(name) and opts[name] not in choices:
            raise Failure(f"Invalid --{name}: expected {' or '.join(choices)}", "bad_args")
    params.update({name: opts.get(name) or None for name in ("sort", "bad_debt", "abandoned")})
    for name in ("max_hf", "min_debt", "min_debt_usd"):
        value = opts.get(name)
        if value and not _DECIMAL.match(value):
            raise Failure(f"Invalid --{name}: expected a non-negative number", "bad_args")
        params[name] = value or None
    market = opts.get("market")
    if market and protocol == "aave-v4":
        _address(market, "--market (a spoke)")
    elif market and not _HASH.match(market):
        raise Failure("Invalid --market: expected 0x followed by 64 hex characters", "bad_args")
    params["market"] = market or None
    live = opts.get("live") == "yes"
    params["live"] = "true" if live else None
    _check_built(opts, protocol)
    body = _job_get(opts, f"lending/{protocol}/borrowers", **params)
    d = body["data"]
    cut = d.get("filter") or {}
    morpho = protocol == "morpho"
    unit = "_usd" if cut.get("unit") == "usd" else ""
    rows = [_borrower_row(b, morpho, unit) for b in d.get("borrowers") or []]
    values = ("debt is in the market's loan token, collateral in its collateral token; debt_usd is US dollars, null "
              "without a price" if morpho else
              "debt_usd and collateral_usd are US dollars" if unit else
              "debt and collateral are in the market's base currency")
    info = d.get("live")
    note = None
    if live:
        note = _live_note(info) if info else "this server has no live view: the ranking is not live"
    return _result(body, rows, protocol=d.get("protocol"), market_id=d.get("market"), spoke=d.get("spoke"),
                   values=values, live=info, live_note=note,
                   matching=d.get("matching"), debtors=d.get("debtors"), bad_debtors=d.get("bad_debtors"),
                   accounts_indexed=d.get("accounts_indexed"), accounts_read=d.get("accounts_read"),
                   unreadable=d.get("unreadable"),
                   unreadable_error=_clean(d["unreadable_error"]) if d.get("unreadable_error") else None,
                   complete_to_block=d.get("complete_to_block"), index_block=d.get("index_block"),
                   min_debt=cut.get("min_debt"), min_debt_unit=cut.get("unit"),
                   min_debt_usd=cut.get("min_debt_usd"), min_debt_unpriced=cut.get("min_debt_unpriced"),
                   excluded=cut.get("excluded"), excluded_bad_debt=cut.get("excluded_bad_debt"),
                   excluded_unpriced=cut.get("excluded_unpriced"), excluded_abandoned=cut.get("excluded_abandoned"),
                   filter_note=_left_out(cut))


# command -> (handler, required positionals, most positionals (None = any), own options, usage)
COMMANDS = {
    "chains": (cmd_chains, 0, 0, (), "chains"),
    "head": (cmd_head, 0, 0, (), "head"),
    "token": (cmd_token, 1, 1, (), "token <address>"),
    "pools": (cmd_pools, 2, 3, ("limit", "offset"),
              "pools <token_a> <token_b> [protocol] [--limit=N] [--offset=N]"),
    "curve_pools": (cmd_curve_pools, 0, 2, (), "curve_pools [limit] [offset]"),
    "pool": (cmd_pool, 1, 1, (), "pool <pool_id>"),
    "liquidity": (cmd_liquidity, 1, 3, ("token_in", "token_out", "sizes_pct"),
                  "liquidity <pool_id> [range_pct] [bins] [--token_in=A] [--token_out=A] [--sizes_pct=P]"),
    "quotes": (cmd_quotes, 3, None, ("token_out",), "quotes <pool_id> <token_in> <amounts> [--token_out=A]"),
    "aave_reserves": (cmd_aave_reserves, 0, 1, (), "aave_reserves [asset]"),
    "aave_v4_reserves": (cmd_aave_v4_reserves, 0, 0, (), "aave_v4_reserves"),
    "morpho_markets": (cmd_morpho_markets, 0, 2, ("loan", "collateral", "listed"),
                       "morpho_markets [limit] [offset] [--loan=A] [--collateral=A] [--listed=true|false]"),
    "morpho_market": (cmd_morpho_market, 1, 1, (), "morpho_market <market_id>"),
    "morpho_vaults": (cmd_morpho_vaults, 0, 2, ("asset",), "morpho_vaults [limit] [offset] [--asset=A]"),
    "morpho_vault": (cmd_morpho_vault, 1, 1, (), "morpho_vault <address>"),
    "positions": (cmd_positions, 1, 2, (), "positions <wallet> [protocols]"),
    "pool_history": (cmd_pool_history, 1, 1, ("from", "to", "interval", "wait"),
                     "pool_history <pool_id> [--from=T] [--to=T] [--interval=1h|1d] [--wait=S]"),
    "aave_history": (cmd_aave_history, 1, 1, ("from", "to", "interval", "wait"),
                     "aave_history <asset> [--from=T] [--to=T] [--interval=1h|1d] [--wait=S]"),
    "morpho_history": (cmd_morpho_history, 1, 1, ("from", "to", "interval", "wait"),
                       "morpho_history <market_id> [--from=T] [--to=T] [--interval=1h|1d] [--wait=S]"),
    "borrowers": (cmd_borrowers, 1, 2, ("sort", "max_hf", "min_debt", "min_debt_usd", "bad_debt", "abandoned",
                                        "market", "build", "live", "wait"),
                  "borrowers <aave-v3|aave-v4|morpho> [limit] [--sort=hf|debt|debt_usd] [--max_hf=X] [--min_debt=X] "
                  "[--min_debt_usd=X] [--bad_debt=include|exclude] [--abandoned=include|exclude] [--market=ID] "
                  "[--build=yes] [--live] [--wait=S]"),
}


def _parse_options(args, allowed):
    """(positionals, options) from --name=value or --name value items."""
    positional, opts = [], {}
    items = iter(args)
    for item in items:
        if not item.startswith("--"):
            positional.append(item)
            continue
        name, sep, value = item[2:].partition("=")
        if name not in allowed:
            raise Failure(f"Unknown option --{name}", "bad_args")
        if name == "live" and not sep:  # a flag; "--live yes" and "--live no" work too
            following = args[args.index(item) + 1:][:1]
            value, sep = (next(items), "=") if following in (["yes"], ["no"]) else ("yes", "=")
        opts[name] = value if sep else next(items, "")
    return positional, opts


def run(command, args):
    handler, least, most, own, usage = COMMANDS[command]
    positional, opts = _parse_options(args, ("chain", "block") + own)
    if len(positional) < least or (most is not None and len(positional) > most):
        raise Failure(f"Usage: {usage} [--chain=N] [--block=B]", "bad_args")
    opts["chain"] = _uint(opts.get("chain") or "1", "chain")
    opts["block"] = opts.get("block") or None
    if opts["block"] and not _BLOCK.match(opts["block"]):
        raise Failure("Invalid block: expected latest, finalized, a block number or 0x-hex", "bad_args")
    if "wait" in own:
        wait = opts.get("wait") or str(DEFAULT_WAIT_S)
        if not _UINT.match(wait) or int(wait) > MAX_WAIT_S:
            raise Failure(f"Invalid --wait: expected 0..{MAX_WAIT_S} seconds", "bad_args")
        opts["wait"], opts["started"] = int(wait), time.monotonic()
    return handler(positional, opts)


def main(args=None):
    if args is None:
        args = sys.argv[1:]
    available = ", ".join(COMMANDS)
    if not args:
        print(json.dumps({"error": f"No command provided. Available: {available}", "code": "bad_args"}))
        return
    command = args[0]
    if command not in COMMANDS:
        print(json.dumps({"error": f"Unknown command: {command}. Available: {available}", "code": "bad_args"}))
        return
    try:
        result = run(command, args[1:])
    except Failure as e:
        result = e.payload
    except (KeyError, TypeError, AttributeError, ValueError) as e:
        result = {"error": f"The {SERVICE} sent an answer this connector does not understand "
                           f"({type(e).__name__}): check that the server and terminal versions match",
                  "code": "unknown"}
    print(json.dumps(result))


if __name__ == "__main__":
    main()
