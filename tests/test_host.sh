#!/usr/bin/env bash
# End-to-end test of the host build against tests/mock_torbox.py: signing in with a device code to each service,
# lists, folder picker, downloads (multi-connection, single connection without Range, broken connections,
# pause/resume, cancel, restart resume), Real-Debrid (token renewal, unrestricted links), Premiumize (the cloud,
# transfers, direct links) and the update check.
set -euo pipefail
here=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)
bin=$here/build/host/debrid-manager
[[ -x $bin ]] || "$here/build.sh" host
work=$(mktemp -d "${TMPDIR:-/tmp}/torbox-test.XXXXXX")
mport=18765 port=18080
base=http://127.0.0.1:$port
pids=()
cleanup() { for p in ${pids[@]+"${pids[@]}"}; do kill "$p" 2>/dev/null || true; done; wait 2>/dev/null || true; }
trap cleanup EXIT

mkdir -p "$work/served"
MOCK_DIR=$work/served python3 -E "$here/tests/mock_torbox.py" $mport > "$work/mock.log" 2>&1 &
pids+=($!)
sport=18323 # a stand-in for shsrv's pkg_install (Stream Install)
python3 -I "$here/tests/fake_shsrv.py" $sport "$work/installs.txt" > "$work/shsrv.log" 2>&1 &
shsrv_pid=$!
pids+=($shsrv_pid)
for _ in $(seq 50); do curl -s -o /dev/null http://127.0.0.1:$mport/ && break; sleep 0.1; done
app_env=(TORBOX_API_BASE=http://127.0.0.1:$mport/v1/api RD_API_BASE=http://127.0.0.1:$mport/rest/1.0 RD_OAUTH_BASE=http://127.0.0.1:$mport/oauth/v2
    PM_API_BASE=http://127.0.0.1:$mport PM_CLIENT_ID=pm-client-1 DEBRID_SIGNIN_INTERVAL_MS=200
    TORBOX_UPDATE_URL=http://127.0.0.1:$mport/repos/x/debrid-manager-ps5/releases/latest TORBOX_APP_DIR=$work/app TORBOX_DOWNLOADS=$work/dl
    TORBOX_ROOTS=$work TORBOX_PORT=$port TORBOX_LOW_SPEED_TIME=2 TORBOX_STALL_MS=4000 TORBOX_RETRY_MAX_MS=500 TORBOX_LEGACY_PORT=0
    TORBOX_SHSRV_PORT=$sport TORBOX_INSTALL_QUIET_MS=1500 TORBOX_INSTALL_STALL_MS=6000 TORBOX_INSTALL_CANCEL_MS=2000 TORBOX_INSTALL_SAVE_MS=300
    TORBOX_TEST_NET_DOWN_FILE=$work/net-down DEBRID_TEST_KILL_SOCKET_FILE=$work/kill-socket
    DEBRID_TEST_FREE_FILE=$work/free DEBRID_SPACE_RESERVE=0 DEBRID_TEST_OTHER_DRIVE=$work/drive2)
start_app() { # [VAR=value ...]: starts the app with the test's settings (and these extra ones)
    env "${app_env[@]}" ${1+"$@"} "$bin" >> "$work/app.log" 2>&1 &
    app_pid=$!
    pids+=($app_pid)
    for _ in $(seq 50); do curl -s "$base/api/status" > /dev/null && return; sleep 0.1; done
    echo "app did not start" >&2; exit 1
}
start_app

fails=0
check() { # name, condition-command...
    local name=$1; shift
    if "$@"; then echo "ok   $name"; else echo "FAIL $name"; fails=$((fails + 1)); fi
}
get() { curl -s "$base/api/$1"; }
post() { local p=$1; shift; curl -s -H 'X-Debrid-Manager: 1' "$@" "$base/api/$p"; }
jq_() { python3 -I -c "import json,sys; d=json.load(sys.stdin); print($1)"; }
file_mode() {
    if [[ $(uname -s) == Darwin ]]; then stat -f %Lp "$1"; else stat -c %a "$1"; fi
}
export -f file_mode
export base mport # the helpers that run inside "bash -c" need these too
export -f post jq_
torbox_logged() { curl -s "$base/api/status" | python3 -I -c 'import json,sys; print(json.load(sys.stdin)["providers"]["torbox"]["logged_in"])'; }
export -f torbox_logged
pm_user() { curl -s "$base/api/status" | python3 -I -c 'import json,sys; u=json.load(sys.stdin)["providers"]["premiumize"]["user"]; print(u["name"], u["premium"], u["premium_until"])'; }
export -f pm_user
tb_app_name() { curl -s "http://127.0.0.1:$mport/control/stats" | jq_ 'd["tb_app"]'; }
export -f tb_app_name

check "UI page served under the new name" bash -c "curl -s $base/ | grep -q 'Debrid Manager'"
check "no key field in the page" bash -c "! curl -s $base/ | grep -q 'type=\"password\"'"
check "QR code library served" bash -c "curl -s $base/qrcodegen.js | grep -q 'QrCode'"
check "three services, Premiumize instead of AllDebrid" bash -c "curl -s $base/ | grep -q 'data-provider=\"premiumize\"' && ! curl -s $base/ | grep -qi alldebrid"
check "not logged in at start" bash -c "[[ \$(curl -s $base/api/status | python3 -I -c 'import json,sys; print(json.load(sys.stdin)[\"providers\"][\"torbox\"][\"logged_in\"])') == False ]]"
check "POST without app header refused" bash -c "[[ \$(curl -s -o /dev/null -w '%{http_code}' -d provider=torbox $base/api/signin) == 403 ]]"
check "no key login any more" bash -c "[[ \$(post login -d provider=torbox --data-urlencode key=test-key-0000 -o /dev/null -w '%{http_code}') == 404 ]]"
check "unknown provider refused" bash -c "[[ \$(post signin -d provider=nope -o /dev/null -w '%{http_code}') == 400 ]]"

# ---------- signing in with a device code ----------
sign_state() { curl -s "$base/api/signin?provider=$1"; }
wait_signin() { # provider, wanted phase (as of the start of the answer), seconds
    for _ in $(seq $(($3 * 10))); do [[ $(sign_state "$1" | jq_ 'd["phase"]') == "$2"* ]] && return 0; sleep 0.1; done
    return 1
}
ctl() { curl -s "http://127.0.0.1:$mport/control?$1" > /dev/null; }
signin_phase() { sign_state "$1" | jq_ 'd["phase"]'; }
signin_logged() { sign_state "$1" | jq_ 'd["logged_in"]'; }
export -f sign_state signin_phase signin_logged
post signin -d provider=torbox > /dev/null
check "sign-in: TorBox is asked for a code" wait_signin torbox waiting 10
r=$(sign_state torbox)
check "sign-in: the code and TorBox's own page (code filled in) are shown" bash -c "python3 -I -c 'import json,sys; d=json.loads(sys.argv[1]); assert d[\"user_code\"]==\"123456\" and d[\"verification_url\"]==\"https://torbox.app/oauth/device?app=DebridManager&code=123456\" and \"tb-device\" not in sys.argv[1]' '$r'"
check "sign-in: TorBox is told the app's name" bash -c "[[ \$(tb_app_name) == DebridManager ]]"
check "sign-in: not logged in while the code waits" bash -c "! test -e $work/app/torbox-key.txt && [[ \$(signin_logged torbox) == False ]]"
post signin -d provider=torbox > /dev/null
check "sign-in: a second start does not restart a running one" wait_signin torbox waiting 10
post signin/cancel -d provider=torbox > /dev/null
check "sign-in: cancel stops it" bash -c "[[ \$(signin_phase torbox) == idle ]]"
ctl tb_signin=approved
sleep 1
check "sign-in: an approval after a cancel is not stored" test ! -e "$work/app/torbox-key.txt"
ctl tb_signin=denied
post signin -d provider=torbox > /dev/null
wait_signin torbox waiting 10 || true
check "sign-in: a code declined on the site stops with a reason" wait_signin torbox failed 10
r=$(sign_state torbox)
check "sign-in: the reason is readable" bash -c "grep -q 'declined on TorBox' <<<'$r'"
ctl tb_signin=pending
ctl tb_signin_fail=1
post signin -d provider=torbox > /dev/null
check "sign-in: no code from the service stops with a reason" wait_signin torbox failed 10
r=$(sign_state torbox)
check "sign-in: that reason is readable" bash -c "grep -q 'could not start the sign-in' <<<'$r'"
ctl tb_signin_fail=0
ctl tb_signin_evil=1
post signin -d provider=torbox > /dev/null
check "sign-in: asks again after a failure" wait_signin torbox waiting 10
r=$(sign_state torbox)
check "sign-in: a foreign address carrying the device code is never shown" bash -c "! grep -q 'evil.example\|tb-device' <<<'$r' && grep -q '\"verification_url\":\"https://tor.box/link\"' <<<'$r'"
ctl tb_signin_evil=0
ctl tb_signin=approved
check "sign-in: approved on the site" wait_signin torbox idle 10
check "sign-in: the key is stored with mode 600" bash -c "[[ $(file_mode $work/app/torbox-key.txt) == 600 ]] && [[ \$(signin_logged torbox) == True ]]"
check "sign-in: the account is shown" bash -c "curl -s $base/api/status | grep -q tester@example.com"
check "key never in status" bash -c "! curl -s $base/api/status | grep -q test-key-0000"
check "device code never leaves the console" bash -c "! grep -rq 'tb-device-secret' $work/app/log.txt $work/app.log"
mkdir -p "$work/dl/sub1" "$work/dl/sub2"
check "folder picker lists dirs" bash -c "curl -s '$base/api/dirs?path=$work/dl' | grep -q '\"dirs\":\[\"sub1\",\"sub2\"\]'"
check "folder picker refuses outside roots" bash -c "curl -s '$base/api/dirs?path=/etc' | grep -q outside"
check "folder picker refuses dot-dot" bash -c "curl -s '$base/api/dirs?path=$work/dl/../..' | grep -q outside"
check "mkdir works" bash -c "curl -s -H 'X-Debrid-Manager: 1' --data-urlencode 'path=$work/dl/new/deep' $base/api/mkdir | grep -q ok && test -d $work/dl/new/deep"

post settings -d connections=6 -d parallel=2 > /dev/null
# Whole torrent (2 files, with folder structure), multi-connection.
post download -d kind=torrents -d id=101 -d file_id=0 --data-urlencode "folder=$work/dl/a" \
    --data-urlencode "subdir=Big Buck Bunny (test)" -d name=movie.mkv > /dev/null
r=$(post download -d kind=torrents -d id=101 -d file_id=0 --data-urlencode "folder=$work/dl/a" \
    --data-urlencode "subdir=Big Buck Bunny (test)" -d name=movie.mkv)
check "duplicate refused" bash -c "grep -q 'already in the queue' <<<'$r'"
post download -d kind=torrents -d id=101 -d file_id=1 --data-urlencode "folder=$work/dl/a" \
    --data-urlencode "subdir=Big Buck Bunny (test)/extras" -d name=poster.jpg > /dev/null
# Web download whose server drops every connection after 7 MiB.
post download -d kind=webdl -d id=201 -d file_id=5 --data-urlencode "folder=$work/dl/b" -d name=flaky.bin > /dev/null
# Direct link without Range support (single stream).
post download -d kind=url --data-urlencode "url=http://127.0.0.1:$mport/files/5000000?norange=1" \
    --data-urlencode "folder=$work/dl/c" -d name=norange.bin > /dev/null
r=$(post download -d kind=url --data-urlencode "url=ftp://x/y" --data-urlencode "folder=$work/dl/c")
check "non-http link refused" bash -c "grep -q 'must start' <<<'$r'"
r=$(post download -d kind=url --data-urlencode "url=http://127.0.0.1:$mport/files/10" --data-urlencode "folder=/etc")
check "download folder outside roots refused" bash -c "grep -q 'not allowed' <<<'$r'"

wait_jobs() { # until no job is queued/starting/downloading, max $1 s
    for _ in $(seq $(($1 * 5))); do
        local j; j=$(get jobs) || j= # no answer (the socket is being reopened) says nothing about the jobs
        [[ $j == *'"jobs"'* ]] && ! grep -q '"state":"\(queued\|starting\|downloading\|unpacking\|moving\)"' <<<"$j" && return 0
        sleep 0.2
    done
    return 1
}
# Server that allows only 2 parallel connections (answers 429 beyond): the other segments wait their turn.
post download -d kind=url --data-urlencode "url=http://127.0.0.1:$mport/files/$((64 * 1048576))?maxconn=2&rate=20000000" \
    --data-urlencode "folder=$work/dl/f" -d name=limited.bin > /dev/null
check "downloads finish" wait_jobs 120
verify() { # file size: byte i must be i % 251
    python3 -I - "$1" "$2" <<'EOF'
import sys
path, size = sys.argv[1], int(sys.argv[2])
data = open(path, "rb").read()
pat = bytes(i % 251 for i in range(251 * 4096))
ok = len(data) == size and all(data[o:o + len(pat)] == pat[:len(data[o:o + len(pat)])] for o in range(0, len(data), len(pat)))
sys.exit(0 if ok else 1)
EOF
}
check "movie.mkv content (6 connections)" verify "$work/dl/a/Big Buck Bunny (test)/movie.mkv" $((60 * 1048576))
check "poster.jpg in subfolder" verify "$work/dl/a/Big Buck Bunny (test)/extras/poster.jpg" $((3 * 1048576))
check "flaky.bin survived broken connections" verify "$work/dl/b/flaky.bin" $((40 * 1048576))
check "norange.bin single stream" verify "$work/dl/c/norange.bin" 5000000
want=$(python3 -I -c "import hashlib; print(hashlib.sha256(bytes(i % 251 for i in range(5000000))).hexdigest())")
check "sha256 endpoint" bash -c "curl -s '$base/api/sha256?path=$work/dl/c/norange.bin' | grep -q $want"
check "picker lists files" bash -c "curl -s '$base/api/dirs?path=$work/dl/c' | grep -q '\"files\":\[{\"name\":\"norange.bin\",\"size\":5000000}'"
check "limited.bin with a 2-connection server limit" verify "$work/dl/f/limited.bin" $((64 * 1048576))
check "no .part left" bash -c "! find $work/dl -name '*.part*' | grep -q ."

# Pause / resume with a throttled multi-connection download.
id=$(post download -d kind=url --data-urlencode "url=http://127.0.0.1:$mport/files/$((48 * 1048576))?rate=1000000" \
    --data-urlencode "folder=$work/dl/d" -d name=slow.bin | jq_ 'd["id"]')
sleep 3
post jobs/pause -d id="$id" > /dev/null
sleep 1.5
check "paused keeps partial + state" bash -c "get() { curl -s $base/api/jobs; }; get | grep -q '\"state\":\"paused\"' && test -f $work/dl/d/slow.bin.part && test -f $work/dl/d/slow.bin.part.state"
done1=$(get jobs | jq_ "[j['done'] for j in d['jobs'] if j['id']==$id][0]")
check "some bytes before pause" test "$done1" -gt 1000000
post jobs/resume -d id="$id" > /dev/null
sleep 3
done2=$(get jobs | jq_ "[j['done'] for j in d['jobs'] if j['id']==$id][0]")
check "resume continued (not restarted)" test "$done2" -gt "$done1"
# Restart the app in the middle of the download: the queue and the partial file survive.
kill "$app_pid"; wait "$app_pid" 2>/dev/null || true
start_app
check "job restored after restart" bash -c "curl -s $base/api/jobs | grep -q slow.bin"
check "resumed download finishes" wait_jobs 120
check "slow.bin content after pause+restart" verify "$work/dl/d/slow.bin" $((48 * 1048576))

# Pause with 2 connections, resume with 8: idle connections split the remaining segments.
post settings -d connections=2 > /dev/null
id=$(post download -d kind=url --data-urlencode "url=http://127.0.0.1:$mport/files/$((64 * 1048576))?rate=1500000" \
    --data-urlencode "folder=$work/dl/g" -d name=steal.bin | jq_ 'd["id"]')
sleep 3
post jobs/pause -d id="$id" > /dev/null
sleep 1.5
post settings -d connections=8 > /dev/null
post jobs/resume -d id="$id" > /dev/null
conns=0 # highest count seen: the download can finish within a few seconds
for _ in $(seq 20); do
    sleep 0.2
    c=$(get jobs | jq_ "[j['conns'] for j in d['jobs'] if j['id']==$id][0]")
    ((c > conns)) && conns=$c
    ((conns >= 6)) && break
done
check "resume with more connections splits segments ($conns)" test "$conns" -ge 6
check "split download finishes" wait_jobs 120
check "steal.bin content" verify "$work/dl/g/steal.bin" $((64 * 1048576))
post settings -d connections=6 > /dev/null

# ---------- Real-Debrid ----------
rdq() { curl -s "$base/api/rd/$1"; }
post signin -d provider=realdebrid > /dev/null
check "RD sign-in: waits for the code" wait_signin realdebrid waiting 10
r=$(sign_state realdebrid)
check "RD sign-in: the code and the plain device page (no device code) are shown" bash -c "python3 -I -c 'import json,sys; d=json.loads(sys.argv[1]); assert d[\"user_code\"]==\"AB12C\" and d[\"verification_url\"]==\"https://real-debrid.com/device\" and \"rd-device\" not in sys.argv[1]' '$r'"
check "RD sign-in: still waiting while the code was not entered" bash -c "[[ \$(signin_phase realdebrid) == waiting ]]"
check "RD sign-in: nothing stored while it waits" test ! -e "$work/app/realdebrid-token.txt"
ctl rd_signin=approved
check "RD sign-in: approved on the site" wait_signin realdebrid idle 10
check "RD: the token and what renews it are stored (600), TorBox kept" bash -c "[[ \$(file_mode $work/app/realdebrid-token.txt) == 600 ]] && [[ \$(file_mode $work/app/realdebrid-refresh.txt) == 600 ]] && test -e $work/app/torbox-key.txt"
check "RD: the account is shown" bash -c "curl -s $base/api/status | grep -q rdtester && curl -s $base/api/status | grep -q premium"
r=$(curl -s $base/api/status)
check "RD: TorBox still logged in" bash -c "[[ \$(torbox_logged) == True ]]"
check "RD: tokens never in status" bash -c "! curl -s $base/api/status | grep -qE 'rd-access|rd-refresh|rd-secret'"
r=$(rdq "torrents?page=1&limit=2")
check "RD: paged torrents (page 1 of 5)" bash -c "python3 -I -c 'import json,sys; d=json.loads(sys.argv[1]); assert d[\"total\"]==5 and len(d[\"data\"])==2 and d[\"data\"][0][\"id\"]==\"RDT1\"' '$r'"
r=$(rdq "torrents?page=3&limit=2")
check "RD: last page" bash -c "python3 -I -c 'import json,sys; d=json.loads(sys.argv[1]); assert len(d[\"data\"])==1 and d[\"data\"][0][\"id\"]==\"RDT5\"' '$r'"
r=$(rdq "info?id=RDT1")
check "RD: selected files paired with links" bash -c "python3 -I -c '
import json,sys; d=json.loads(sys.argv[1]); f=d[\"files\"]
assert d[\"paired\"] and [x[\"id\"] for x in f]==[1,3], f
assert f[0][\"link\"].endswith(\"EPISODE1\") and f[1][\"link\"].endswith(\"SUBS1\") and d[\"links\"]==[]' '$r'"
r=$(rdq "info?id=RDT2")
check "RD: packed torrent gives its links apart" bash -c "python3 -I -c '
import json,sys; d=json.loads(sys.argv[1])
assert not d[\"paired\"] and len(d[\"files\"])==3 and all(x[\"link\"] is None for x in d[\"files\"]) and len(d[\"links\"])==1' '$r'"
check "RD: history" bash -c "rdq() { curl -s $base/api/rd/\$1; }; rdq 'downloads?page=1' | grep -q history.iso"
check "RD: bad id refused" bash -c "curl -s '$base/api/rd/info?id=../x' | grep -q 'bad torrent id'"
curl -s "http://127.0.0.1:$mport/control?rd_429=2" > /dev/null
check "RD: 429 waited out" bash -c "curl -s -m 30 '$base/api/rd/torrents?page=1' | grep -q RDT1"
# The token of a sign-in runs out: it is renewed with the refresh token and the call is made again.
ctl rd_expire=1
check "RD: a token that ran out is renewed, the call still works" bash -c "rdq() { curl -s $base/api/rd/\$1; }; rdq 'torrents?page=1' | grep -q RDT1"
n=$(curl -s "http://127.0.0.1:$mport/control/stats" | jq_ 'd["rd_refresh"]')
check "RD: renewed once ($n refresh)" test "$n" -eq 1
# It runs out a second time: renewed again (the client secret and the new refresh token were kept).
ctl rd_expire=1
check "RD: a second time it is renewed again" bash -c "rdq() { curl -s $base/api/rd/\$1; }; rdq 'torrents?page=1' | grep -q RDT1"
n=$(curl -s "http://127.0.0.1:$mport/control/stats" | jq_ 'd["rd_refresh"]')
check "RD: renewed a second time ($n refreshes)" test "$n" -eq 2
check "RD: what renews the token keeps its four parts, none a copy of the token" bash -c "python3 -I - '$work/app/realdebrid-refresh.txt' '$work/app/realdebrid-token.txt' <<'PY'
import sys
lines = open(sys.argv[1]).read().split('\n')
token = open(sys.argv[2]).read().strip()
sys.exit(0 if len(lines) == 5 and all(lines[i] for i in range(4)) and token not in lines and lines[1] != token else 1)
PY"
post settings -d connections=6 > /dev/null
# Download all of RDT1 the way the page does: selected files with folder structure; one hoster link named by RD.
post download -d kind=rd --data-urlencode "url=https://real-debrid.com/d/EPISODE1" -d name=e01.mkv \
    --data-urlencode "subdir=Show S01" --data-urlencode "folder=$work/dl/rd" > /dev/null
post download -d kind=rd --data-urlencode "url=https://real-debrid.com/d/SUBS1" -d name=e01.srt \
    --data-urlencode "subdir=Show S01/Subs" --data-urlencode "folder=$work/dl/rd" > /dev/null
post download -d kind=rd --data-urlencode "url=https://real-debrid.com/d/PACKED" -d name= \
    --data-urlencode "folder=$work/dl/rd" > /dev/null
post download -d kind=rd --data-urlencode "url=https://unsupported.example/file/1" -d name= \
    --data-urlencode "folder=$work/dl/rd" > /dev/null
check "RD: downloads finish" wait_jobs 120
check "RD: e01.mkv content" verify "$work/dl/rd/Show S01/e01.mkv" $((20 * 1048576))
check "RD: e01.srt in Subs" verify "$work/dl/rd/Show S01/Subs/e01.srt" $((3 * 1048576))
check "RD: unnamed link named by Real-Debrid" verify "$work/dl/rd/Packed.rar" $((5 * 1048576))
check "RD: unsupported hoster fails readably" bash -c "curl -s $base/api/jobs | grep -q 'unsupported hoster'"
# A direct link that expires while the download is paused: resumed with a fresh unrestrict, not restarted.
curl -s "http://127.0.0.1:$mport/control?rd_ttl=4" > /dev/null
id=$(post download -d kind=rd --data-urlencode "url=https://real-debrid.com/d/SLOW" -d name=slow-rd.bin \
    --data-urlencode "folder=$work/dl/rd2" | jq_ 'd["id"]')
sleep 3
post jobs/pause -d id="$id" > /dev/null
sleep 1.5
before=$(get jobs | jq_ "[j['done'] for j in d['jobs'] if j['id']==$id][0]")
sleep 4
post jobs/resume -d id="$id" > /dev/null
check "RD: expired link download finishes" wait_jobs 120
check "RD: slow-rd.bin content" verify "$work/dl/rd2/slow-rd.bin" $((40 * 1048576))
n=$(curl -s "http://127.0.0.1:$mport/control/stats" | jq_ 'd["unrestrict"]["https://real-debrid.com/d/SLOW"]')
check "RD: expired link unrestricted again ($n calls, $before bytes kept)" bash -c "test $n -ge 2 && test $before -gt 1000000"
curl -s "http://127.0.0.1:$mport/control?rd_ttl=600" > /dev/null
check "RD: queue file has no direct links" bash -c "! grep -q rdfile $work/app/queue.tsv"
ctl rd_expire=1
ctl rd_deny_refresh=1
check "RD: a refused renewal says to log in again" bash -c "rdq() { curl -s $base/api/rd/\$1; }; rdq 'torrents?page=1' | grep -q 'log in again'"
ctl rd_deny_refresh=0
check "RD: works again once renewed" bash -c "rdq() { curl -s $base/api/rd/\$1; }; rdq 'torrents?page=1' | grep -q RDT1"
check "RD: queue file has no direct links" bash -c "! grep -q rdfile $work/app/queue.tsv"
post logout -d provider=realdebrid > /dev/null
check "RD: logout removes the token and its renewal, keeps TorBox" bash -c "test ! -e $work/app/realdebrid-token.txt && test ! -e $work/app/realdebrid-refresh.txt && test -e $work/app/torbox-key.txt"
check "RD: lists refused after logout" bash -c "curl -s '$base/api/rd/torrents' | grep -q 'not logged in'"
check "RD: tokens and direct links not in logs" bash -c "! grep -rqE 'rd-access|rd-refresh|rd-secret|rdfile' $work/app/log.txt $work/app.log"

# ---------- Stream Install (shsrv's pkg_install is played by tests/fake_shsrv.py) ----------
ins_state() { get streams | jq_ "[x['install']+' '+x['status']+' '+x['content_id']+' '+x['error'] for x in d['streams'] if x['id']=='${1:0:8}'][0]"; }
wait_install() { # token, wanted state prefix, seconds
    for _ in $(seq $(($3 * 5))); do [[ $(ins_state "$1") == $2* ]] && return 0; sleep 0.2; done
    return 1
}
# ---------- Premiumize ----------
pmq() { curl -s "$base/api/pm/$1"; }
check "PM: lists refused before the sign-in" bash -c "curl -s '$base/api/pm/folder' | grep -q 'not logged in'"
post signin -d provider=premiumize > /dev/null
check "PM sign-in: waits for the code" wait_signin premiumize waiting 10
r=$(sign_state premiumize)
check "PM sign-in: the code and Premiumize's own page (code filled in) are shown" bash -c "python3 -I -c 'import json,sys; d=json.loads(sys.argv[1]); assert d[\"user_code\"]==\"PMAB-1234\" and d[\"verification_url\"]==\"https://www.premiumize.me/device?user_code=PMAB-1234\" and \"pm-device\" not in sys.argv[1]' '$r'"
ctl pm_signin=approved
check "PM sign-in: approved on the site" wait_signin premiumize idle 10
check "PM: the token is stored (600), the others kept" bash -c "[[ \$(file_mode $work/app/premiumize-token.txt) == 600 ]] && test -e $work/app/torbox-key.txt"
check "PM: the account is shown (customer id, premium and until when)" bash -c "[[ \$(pm_user) == '1234567 True 1893456000' ]]"
check "PM: token never in status" bash -c "! curl -s $base/api/status | grep -q pm-test-token"
check "PM: device code never leaves the console" bash -c "! grep -rq 'pm-device-secret' $work/app/log.txt $work/app/log"
r=$(pmq folder)
check "PM: the cloud's root lists its folders and files" bash -c "python3 -I -c 'import json,sys; d=json.loads(sys.argv[1]); assert [f[\"id\"] for f in d[\"folders\"]]==[\"fpack\"] and [f[\"name\"] for f in d[\"files\"]]==[\"movie.mkv\",\"game.pkg\"] and d[\"files\"][1][\"size\"]==16*1048576' '$r'"
check "PM: no download link goes to the browser" bash -c "! grep -q '/pmfile/' <<<'$r'"
r=$(pmq "folder?id=fpack")
check "PM: a folder lists what is in it" bash -c "python3 -I -c 'import json,sys; d=json.loads(sys.argv[1]); assert d[\"name\"]==\"Movie Pack\" and [f[\"name\"] for f in d[\"files\"]]==[\"trailer.mp4\"]' '$r'"
check "PM: bad folder id refused" bash -c "curl -s '$base/api/pm/folder?id=..%2Fx' | grep -q 'bad folder id'"
check "PM: unknown folder readable" bash -c "curl -s '$base/api/pm/folder?id=zzz' | grep -q 'not found on Premiumize'"
r=$(pmq transfers)
check "PM: transfers listed with their state" bash -c "python3 -I -c 'import json,sys; d=json.loads(sys.argv[1]); t=d[\"transfers\"]; assert [x[\"id\"] for x in t]==[\"t1\",\"t2\",\"t3\",\"t4\"] and t[2][\"progress\"]==0.42 and t[2][\"status\"]==\"running\"' '$r'"
r=$(pmq "unlock?url=https%3A%2F%2F1fichier.com%2F%3FPMOVIE")
check "PM: a hoster link shows what it would download" bash -c "python3 -I -c 'import json,sys; d=json.loads(sys.argv[1]); assert [c[\"path\"] for c in d[\"content\"]]==[\"Movie Pack/movie.mkv\",\"Movie Pack/Extras/trailer.mp4\"] and d[\"content\"][1][\"size\"]==4*1048576' '$r'"
check "PM: unsupported host readable" bash -c "curl -s '$base/api/pm/unlock?url=https%3A%2F%2Funsupported.example%2Fx' | grep -q 'unsupported host'"
# Downloads: a file of the cloud by its id, a hoster link through Premiumize (one entry of its answer), an unsupported host.
post download -d kind=pmfile --data-urlencode url=f1 -d name=movie.mkv --data-urlencode "subdir=Movie Pack" \
    --data-urlencode "folder=$work/dl/pm" > /dev/null
post download -d kind=pm --data-urlencode "url=https://1fichier.com/?PMOVIE" -d file_id=1 -d name=trailer.mp4 \
    --data-urlencode "subdir=Movie Pack/Extras" --data-urlencode "folder=$work/dl/pm" > /dev/null
post download -d kind=pm --data-urlencode "url=https://1fichier.com/?PMOVIE" -d file_id=0 -d name= \
    --data-urlencode "folder=$work/dl/pm2" > /dev/null
post download -d kind=pm --data-urlencode "url=https://unsupported.example/file/3" -d file_id=0 -d name= \
    --data-urlencode "folder=$work/dl/pm2" > /dev/null
check "PM: downloads finish" wait_jobs 120
check "PM: a cloud file downloads (movie.mkv)" verify "$work/dl/pm/Movie Pack/movie.mkv" $((20 * 1048576))
check "PM: a hoster link downloads its own file (trailer.mp4)" verify "$work/dl/pm/Movie Pack/Extras/trailer.mp4" $((4 * 1048576))
check "PM: an unnamed entry is named by Premiumize" verify "$work/dl/pm2/movie.mkv" $((20 * 1048576))
check "PM: unsupported host fails readably" bash -c "curl -s $base/api/jobs | grep -q 'unsupported host'"
n=$(curl -s "http://127.0.0.1:$mport/control/stats" | jq_ 'd["pm_directdl"].get("https://unsupported.example/file/3", 0)')
check "PM: unsupported host not retried ($n calls)" test "$n" -eq 1
check "PM: queue file has no direct links" bash -c "! grep -q /pmfile/ $work/app/queue.tsv"
# Stream Install of a file in the cloud.
r=$(post install -d kind=pmfile --data-urlencode url=f2 -d name=pmgame.pkg)
mtok=$(jq_ 'd.get("token", "")' <<<"$r")
check "install: a Premiumize cloud file installs too" wait_install "$mtok" installed 60
check "install: its bytes are exact" bash -c "grep -q '^pmgame.pkg ok $((16 * 1048576))$' $work/installs.txt"
post stream/remove -d id="${mtok:0:8}" > /dev/null
post logout -d provider=premiumize > /dev/null
check "PM: logout keeps TorBox" bash -c "test ! -e $work/app/premiumize-token.txt && test -e $work/app/torbox-key.txt"
check "PM: lists refused after logout" bash -c "curl -s '$base/api/pm/folder' | grep -q 'not logged in'"
check "PM: token and direct links not in logs" bash -c "! grep -rqE 'pm-test-token|pmfile' $work/app/log.txt $work/app/log"

# ---------- streaming to the PS5 package installer ----------
r=$(post stream -d kind=url --data-urlencode "url=http://127.0.0.1:$mport/files/$((80 * 1048576))?drop=3000000")
surl=$(jq_ 'd.get("url", "")' <<<"$r")
check "stream: created with size" bash -c "python3 -I -c 'import json,sys; d=json.loads(sys.argv[1]); assert d[\"ok\"] and d[\"size\"]==80*1048576 and \"/stream/\" in d[\"url\"]' '$r'"
check "stream: HEAD gives size and ranges" bash -c "curl -s -I '$surl' | tr -d '\r' | grep -q 'Content-Length: $((80 * 1048576))' && curl -s -I '$surl' | grep -qi 'accept-ranges: bytes'"
check "stream: unknown token refused" bash -c "[[ \$(curl -s -o /dev/null -w '%{http_code}' $base/stream/0123456789abcdef0123456789abcdef/x.pkg) == 404 ]]"
stream_read() { # url: the installer's pattern (header, tail, then 18 MiB ranges two at a time) must give exact bytes
    python3 -I - "$1" "$2" <<'EOF'
import sys, threading, urllib.request
u, size = sys.argv[1], int(sys.argv[2])
def get(a, b):
    return urllib.request.urlopen(urllib.request.Request(u, headers={"Range": "bytes=%d-%d" % (a, b)})).read()
def ok(data, start):
    return all(data[i] == (start + i) % 251 for i in range(len(data)))
good = ok(get(0, 65535), 0) and ok(get(size - 65536, size - 1), size - 65536)
chunk = 18 << 20
starts, res = list(range(65536, size, chunk)), {}
def worker():
    while starts:
        try:
            a = starts.pop(0)
        except IndexError:
            return
        res[a] = get(a, min(a + chunk, size) - 1)
ts = [threading.Thread(target=worker) for _ in range(2)]
[t.start() for t in ts]
[t.join() for t in ts]
good = good and sum(len(v) for v in res.values()) == size - 65536 and all(ok(v, a) for a, v in res.items())
sys.exit(0 if good else 1)
EOF
}
check "stream: installer read pattern through a dropping server" stream_read "$surl" $((80 * 1048576))
kill "$app_pid"; wait "$app_pid" 2>/dev/null || true
start_app
check "stream: same URL works after a restart" bash -c "curl -s -r 1048576-2097151 '$surl' | python3 -I -c 'import sys; d=sys.stdin.buffer.read(); sys.exit(0 if len(d)==1048576 and all(d[i]==(1048576+i)%251 for i in range(len(d))) else 1)'"
check "stream: listed" bash -c "curl -s $base/api/streams | grep -q '\"requests\"'"

for _ in $(seq 50); do (echo > /dev/tcp/127.0.0.1/$sport) 2>/dev/null && break; sleep 0.1; done
r=$(post install -d kind=url --data-urlencode "url=http://127.0.0.1:$mport/files/$((60 * 1048576))?drop=3000000" -d name=game.pkg)
itok=$(jq_ 'd.get("token", "")' <<<"$r")
check "install: started through shsrv" bash -c "test -n '$itok'"
check "install: content id from shsrv" bash -c "[[ \$(get() { curl -s $base/api/\$1; }; get streams | grep -c TORBOXTESTPKG) -ge 1 ]]"
check "install: delivered and marked installed" wait_install "$itok" installed 60
check "install: the PS5's reads were exact" bash -c "grep -q '^game.pkg ok $((60 * 1048576))$' $work/installs.txt"
r=$(post stream/remove -d id="${itok:0:8}")
check "install: removed from the list" bash -c "! curl -s $base/api/streams | grep -q '${itok:0:8}'"
r=$(post install -d kind=torrents -d id=101 -d file_id=0 -d name=movie.pkg)
ttok=$(jq_ 'd.get("token", "")' <<<"$r")
check "install: a TorBox file installs too" wait_install "$ttok" installed 60
check "install: TorBox bytes exact" bash -c "grep -q '^movie.pkg ok $((60 * 1048576))$' $work/installs.txt"
r=$(post install -d kind=url --data-urlencode "url=http://127.0.0.1:$mport/files/$((80 * 1048576))" -d name=partial.pkg)
ptok=$(jq_ 'd.get("token", "")' <<<"$r")
check "install: a PS5 that stops pulling shows as failed" wait_install "$ptok" failed 60
check "install: the failure says why" bash -c "curl -s $base/api/streams | grep -q 'stopped downloading the package'"
# Progress and speed move while it installs (not only when each 18 MiB request ends).
r=$(post install -d kind=url --data-urlencode "url=http://127.0.0.1:$mport/files/$((48 * 1048576))?rate=1000000" -d name=slow.pkg)
stok=$(jq_ 'd.get("token", "")' <<<"$r")
samples=""
for _ in $(seq 10); do
    sleep 0.5
    samples+="$(get streams | jq_ "[str(x['served'])+':'+str(int(x['speed'])) for x in d['streams'] if x['id']=='${stok:0:8}'][0]") "
done
smooth() {
    python3 -I - "$1" <<'EOF'
import sys
pts = [tuple(map(int, p.split(":"))) for p in sys.argv[1].split()]
served = [p[0] for p in pts]
steps = [b - a for a, b in zip(served, served[1:]) if b > a]
# counted while a request runs: steps smaller than one whole 18 MiB installer request, and a speed shown
sys.exit(0 if len(steps) >= 2 and any(x < 18 * 1048576 for x in steps) and any(p[1] > 0 for p in pts) else 1)
EOF
}
check "install: progress grows smoothly and speed is shown ($samples)" smooth "$samples"
check "install: slow one finishes" wait_install "$stok" installed 90
# A server restart in the middle: progress carries on from where it was, and the install still finishes.
r=$(post install -d kind=url --data-urlencode "url=http://127.0.0.1:$mport/files/$((120 * 1048576))?rate=1500000" -d name=restart.pkg)
rtok=$(jq_ 'd.get("token", "")' <<<"$r")
served_of() { get streams | jq_ "[x['served'] for x in d['streams'] if x['id']=='${1:0:8}'][0]"; }
for _ in $(seq 100); do (( $(served_of "$rtok") > 30 * 1048576 )) && break; sleep 0.2; done
sleep 1
before=$(served_of "$rtok")
kill "$app_pid"; wait "$app_pid" 2>/dev/null || true
start_app
after=$(served_of "$rtok")
check "install: progress kept across a restart ($before -> $after)" test "$after" -ge $((before - 8 * 1048576))
check "install: finishes after the restart" wait_install "$rtok" installed 120
check "install: bytes exact across the restart" bash -c "grep -q '^restart.pkg ok $((120 * 1048576))$' $work/installs.txt"
# Cancelled on the PS5: the installer hangs up mid-transfer and never comes back.
r=$(post install -d kind=url --data-urlencode "url=http://127.0.0.1:$mport/files/$((80 * 1048576))" -d name=cancel.pkg)
ctok=$(jq_ 'd.get("token", "")' <<<"$r")
check "install: a cancel on the PS5 shows as stopped" wait_install "$ctok" stopped 30
check "install: says it stopped on the PS5" bash -c "curl -s $base/api/streams | grep -q 'stopped on the PS5'"
r=$(post stream/remove -d id="${ctok:0:8}")
check "install: a stopped one can be removed" bash -c "! curl -s $base/api/streams | grep -q '${ctok:0:8}'"
# Stop from the page: a running install is refused without force, stopped and removed with it.
r=$(post install -d kind=url --data-urlencode "url=http://127.0.0.1:$mport/files/$((200 * 1048576))?rate=500000" -d name=stopme.pkg)
xtok=$(jq_ 'd.get("token", "")' <<<"$r")
wait_install "$xtok" installing 20 || true
sleep 2
r=$(post stream/remove -d id="${xtok:0:8}")
check "install: a running one is not removed without Stop" bash -c "grep -q 'use Stop' <<<'$r'"
r=$(post stream/remove -d id="${xtok:0:8}" -d force=1)
gone_soon() { for _ in $(seq 75); do curl -s $base/api/streams | grep -q "$1" || return 0; sleep 0.2; done; return 1; }
check "install: Stop removes it" gone_soon "${xtok:0:8}"
check "install: after Stop its URL is refused" bash -c "[[ \$(curl -s -o /dev/null -w '%{http_code}' -r 0-99 $base/stream/$xtok/stopme.pkg) == 404 ]]"
kill $shsrv_pid; wait $shsrv_pid 2>/dev/null || true
post install -d kind=url --data-urlencode "url=http://127.0.0.1:$mport/files/$((8 * 1048576))" -d name=noshell.pkg > "$work/noshell.json"
check "install: no shsrv gives a readable error" grep -q "shsrv, port $sport) is not running" "$work/noshell.json"
python3 -I "$here/tests/fake_shsrv.py" $sport "$work/installs.txt" >> "$work/shsrv.log" 2>&1 &
shsrv_pid=$!
pids+=($shsrv_pid)
r=$(post install -d kind=nope --data-urlencode "url=http://x/y.pkg")
check "install: bad kind refused" bash -c "grep -q 'kind must be' <<<'$r'"

# ---------- update check ----------
r=$(get update)
check "update: newer release offered" bash -c "python3 -I -c 'import json,sys; d=json.loads(sys.argv[1]); assert d[\"newer\"] and d[\"latest\"]==\"v9.9.9\" and d[\"url\"].endswith(\"v9.9.9\")' '$r'"
cur=$(jq_ 'd["current"]' <<<"$r")
curl -s "http://127.0.0.1:$mport/control?release=v$cur" > /dev/null
r=$(get "update?fresh=1")
check "update: same version is not newer" bash -c "python3 -I -c 'import json,sys; d=json.loads(sys.argv[1]); assert not d[\"newer\"] and d[\"latest\"]==\"v$cur\"' '$r'"
curl -s "http://127.0.0.1:$mport/control?release=v0.9.0" > /dev/null
check "update: older release is not newer" bash -c "get() { curl -s $base/api/\$1; }; get 'update?fresh=1' | grep -q '\"newer\":false'"
curl -s "http://127.0.0.1:$mport/control?release=none" > /dev/null
check "update: no release yet readable" bash -c "curl -s '$base/api/update?fresh=1' | grep -q 'no release published yet'"
curl -s "http://127.0.0.1:$mport/control?release=v9.9.9" > /dev/null

# ---------- rest mode ----------
# On the console the process keeps running through rest mode, but the system closes its listening socket and
# takes the network away until it wakes. Here: SIGCONT (what the console sends on waking) and "no network
# address" (a file the host build reads instead of the console's address).
netfile=$work/net-down
page_up() { curl -s -m 2 "$base/api/status" | grep -q providers; }
listens() { grep -c "listening on port $port" "$work/app/log.txt"; }
wake_app() { # the console resumes; returns when the page is served on its new socket
    local n; n=$(listens)
    kill -CONT "$app_pid"
    for _ in $(seq 75); do (( $(listens) > n )) && page_up && return 0; sleep 0.2; done
    return 1
}
id=$(post download -d kind=url --data-urlencode "url=http://127.0.0.1:$mport/files/$((48 * 1048576))?rate=1200000" \
    --data-urlencode "folder=$work/dl/rest" -d name=rest.bin | jq_ 'd["id"]')
sleep 2
woke=0
wake_app && woke=1
check "rest mode: a resume is noticed and the page's socket reopened" bash -c "[[ $woke == 1 ]] && grep -q 'console woke up: closing the page' $work/app.log"
touch "$netfile" # the network goes away
page_down() { ! curl -s -m 1 "$base/api/status" > /dev/null; }
for _ in $(seq 60); do page_down && break; sleep 0.2; done
check "rest mode: with no network the page stops answering" page_down
sleep 4
check "rest mode: the download kept running meanwhile" bash -c "! curl -s $base/api/jobs | grep -q 'rest.bin.*\"state\":\"failed\"'"
rm -f "$netfile" # the console wakes up and the network is back
for _ in $(seq 125); do page_up && break; sleep 0.2; done
check "rest mode: the page answers again on a new socket" page_up
check "rest mode: reopening was logged" bash -c "grep -q 'closing the page' $work/app/log.txt && [[ \$(grep -c 'listening on port $port' $work/app/log.txt) -ge 3 ]]"
check "rest mode: the download finishes" wait_jobs 120
check "rest mode: rest.bin content" verify "$work/dl/rest/rest.bin" $((48 * 1048576))

# A download that is waiting to retry when the console wakes up asks its service for a new link with a fresh
# signed-in request (the old session ended with rest mode), and finishes.
curl -s -H 'X-Debrid-Manager: 1' -d provider=realdebrid "$base/api/signin" > /dev/null
ctl rd_signin=approved
for _ in $(seq 40); do curl -s "$base/api/signin?provider=realdebrid" | grep -q '"logged_in":true' && break; sleep 0.3; done
ctl rd_unrestrict_down=6
id=$(post download -d kind=rd --data-urlencode "url=https://real-debrid.com/d/HIST" -d name=after-rest.iso \
    --data-urlencode "folder=$work/dl/rest2" | jq_ 'd["id"]')
sleep 1.2 # a few unanswered link requests: the download is waiting to try again
wake_app || true
check "rest mode: the download waiting to retry finishes after waking up" wait_jobs 60
check "rest mode: after-rest.iso content" verify "$work/dl/rest2/after-rest.iso" $((9 * 1048576))
check "rest mode: it asked for a new link on waking up" bash -c "grep -q 'the console was in rest mode, asking for a new link' $work/app/log.txt"
n=$(curl -s "http://127.0.0.1:$mport/control/stats" | jq_ 'd["unrestrict"]["https://real-debrid.com/d/HIST"]')
check "rest mode: each attempt made its own signed-in link request ($n calls)" test "$n" -eq 7
post logout -d provider=realdebrid > /dev/null

# The system can also kill the page's socket with no wake-up at all.
touch "$work/kill-socket"
for _ in $(seq 50); do [[ ! -e $work/kill-socket ]] && break; sleep 0.1; done
sleep 1
for _ in $(seq 50); do page_up && break; sleep 0.2; done
check "a dead socket is noticed and replaced" bash -c "grep -q 'socket stopped working' $work/app/log.txt && curl -s -m 2 $base/api/status | grep -q providers"

# ---------- shared settings, unpacking, disk space ----------
cp "$here"/tests/fixtures/old.part*.rar "$here/tests/fixtures/locked.zip" "$work/served/"
python3 -I - "$work/served" <<'PY'
import io, sys, zipfile
d = sys.argv[1]
inner = io.BytesIO()
with zipfile.ZipFile(inner, "w") as z:
    z.writestr("game.pkg", b"P" * 300000)
with zipfile.ZipFile(d + "/release.zip", "w") as z:
    z.writestr("cd1/inner.zip", inner.getvalue())
    z.writestr("info.txt", "hello")
PY
job_field() { get jobs | jq_ "([j for j in d['jobs'] if j['id']==$1] or [{}])[0].get('$2')"; }
wait_job() { # id, state, seconds
    for _ in $(seq $(($3 * 10))); do [[ $(job_field "$1" state) == "$2" ]] && return 0; sleep 0.1; done
    echo "     job $1 is $(job_field "$1" state): $(job_field "$1" err)"; return 1
}
fetch() { # folder name [more curl args]: queues a file served from $work/served, prints the job id
    local folder=$1 name=$2; shift 2
    post download -d kind=url --data-urlencode "url=http://127.0.0.1:$mport/local/$name" -d "name=$name" \
        --data-urlencode "folder=$folder" "$@" | jq_ 'd.get("id", d.get("error"))'
}
post jobs/clear > /dev/null
post settings --data-urlencode "folder=$work/dl/default" > /dev/null
check "settings: the download folder is saved and reported" bash -c \
    "[[ \$(curl -s $base/api/status | python3 -I -c 'import json,sys; print(json.load(sys.stdin)[\"default_folder\"])') == $work/dl/default ]] && grep -q 'folder=$work/dl/default' $work/app/settings.txt"
check "settings: a folder outside the drives is refused" bash -c \
    "[[ \$(curl -s -o /dev/null -w '%{http_code}' -H 'X-Debrid-Manager: 1' -d folder=/etc $base/api/settings) == 403 ]]"

u=$work/dl/unzip
id=$(fetch "$u" release.zip)
check "unpack: a zip inside a zip is unpacked after downloading" wait_job "$id" done 30
check "unpack: the files land in the download folder, the archives are gone" bash -c \
    "[[ \$(cd $u && find . -type f | LC_ALL=C sort | tr '\n' ' ') == './game.pkg ./info.txt ' ]]"

r=$work/dl/unrar
a=$(fetch "$r" old.part1.rar); wait_job "$a" done 20 || true
sleep 0.5
check "unpack: one part alone waits for the others" bash -c "[[ -f $r/old.part1.rar && \$(curl -s $base/api/jobs) == *'download all of them'* ]]"
b=$(fetch "$r" old.part2.rar); wait_job "$b" done 20 || true
c=$(fetch "$r" old.part3.rar); wait_job "$c" done 30 || true
check "unpack: the last part unpacks the set and removes it" bash -c \
    "[[ \$(cd $r && ls | tr '\n' ' ') == 'LibarchiveAddingTest.html ' ]]"

p=$work/dl/locked
id=$(fetch "$p" locked.zip)
check "password: a locked archive fails and is kept" wait_job "$id" failed 20
check "password: the page is told it needs one" test "$(job_field "$id" needpass)" = True
post jobs/password -d "id=$id" -d password=wrong > /dev/null
sleep 1
check "password: a wrong one asks again" bash -c "[[ \$(curl -s $base/api/jobs) == *'wrong password'* ]]"
# It still asks after a restart, and the password itself was never written down.
kill "$app_pid"; wait "$app_pid" 2>/dev/null || true
start_app
id=$(get jobs | jq_ "[j['id'] for j in d['jobs'] if j['name'] == 'locked.zip'][0]") # numbers are new after a restart
check "password: still asked for after a restart" test "$(job_field "$id" needpass)" = True
check "password: never written to the queue or the log" bash -c "! grep -q 'wrong\b.*test\|password=' $work/app/queue.tsv $work/app/log.txt"
post jobs/password -d "id=$id" -d password=test > /dev/null
check "password: the right one unpacks" wait_job "$id" done 20
check "password: the file is there and the zip is gone" bash -c "[[ -s $p/secret.txt && ! -e $p/locked.zip ]]"

post settings -d unpack=0 > /dev/null
k=$work/dl/keep-zip
id=$(fetch "$k" release.zip); wait_job "$id" done 20 || true
check "unpack: switched off, the archive stays as it is" bash -c "[[ \$(ls $k) == release.zip ]]"
post settings -d unpack=1 > /dev/null

mkdir -p "$work/small" "$work/dl/big"
printf '%s 1000000\n%s 100000000000\n' "$work/small" "$work/dl/big" > "$work/free"
code=$(post download -d kind=url --data-urlencode "url=http://127.0.0.1:$mport/files/5000000" -d name=big.bin -d size=5000000 \
    --data-urlencode "folder=$work/small" -o "$work/nospace.json" -w '%{http_code}')
check "space: a download that cannot fit is refused ($code)" bash -c "[[ $code == 507 ]] && grep -q '\"nospace\":true' $work/nospace.json"
check "space: an archive needs room to be unpacked too" bash -c \
    "[[ \$(curl -s '$base/api/space?folder=$work/small&need=600000&archive=600000') == *'\"fits\":false'* ]]"
check "space: what fits is accepted" bash -c "[[ \$(curl -s '$base/api/space?folder=$work/small&need=600000') == *'\"fits\":true'* ]]"

# Size not known beforehand: caught when the download starts, and it can go elsewhere.
id=$(post download -d kind=url --data-urlencode "url=http://127.0.0.1:$mport/files/5000000" -d name=late.bin \
    --data-urlencode "folder=$work/small" | jq_ 'd["id"]')
check "space: found when it starts" wait_job "$id" failed 20
check "space: the page is told it is the space" test "$(job_field "$id" nospace)" = True
post jobs/move -d "id=$id" --data-urlencode "folder=$work/dl/big" > /dev/null
check "space: moved to a folder with room, it downloads" wait_job "$id" done 30
check "space: moved download content" verify "$work/dl/big/late.bin" 5000000
rm -f "$work/free"

# A half-done download moves with what it has: on the same drive and to another one.
for target in "$work/dl/moved" "$work/drive2/moved"; do
    rm -rf "$work/dl/half"
    id=$(post download -d kind=url --data-urlencode "url=http://127.0.0.1:$mport/files/$((40 * 1048576))?rate=2000000" \
        -d name=half.bin --data-urlencode "folder=$work/dl/half" | jq_ 'd["id"]')
    sleep 2.5
    post jobs/pause -d "id=$id" > /dev/null; wait_job "$id" paused 20 || true
    had=$(job_field "$id" done)
    post jobs/move -d "id=$id" --data-urlencode "folder=$target" > /dev/null
    check "move to ${target#"$work/"}: keeps what it had ($had bytes) and finishes" wait_job "$id" done 90
    check "move to ${target#"$work/"}: content whole, nothing left behind" bash -c \
        "[[ -z \$(ls $work/dl/half 2>/dev/null) ]] && grep -q 'resumed' $work/app/log.txt && [[ \$(wc -c < $target/half.bin) -eq $((40 * 1048576)) ]]"
    check "move to ${target#"$work/"}: bytes exact" verify "$target/half.bin" $((40 * 1048576))
    post jobs/clear > /dev/null
done

check "unpacking on real zip and rar files (tests/test_unpack.sh)" bash -c "'$BASH' '$here/tests/test_unpack.sh' > $work/unpack.log 2>&1"

# ---------- the page itself ----------
if command -v node > /dev/null; then
    check "an open page does not keep reloading" node "$here/tests/test_page.js"
else
    echo "skip an open page does not keep reloading (no node)"
fi

# ---------- one copy at a time: sending the payload again replaces the running server ----------
# only unfinished downloads are kept in the queue, so one is still running when it is replaced
kid=$(post download -d kind=url --data-urlencode "url=http://127.0.0.1:$mport/files/$((64 * 1048576))?rate=500000" \
    --data-urlencode "folder=$work/dl/keep" -d name=keep.bin | jq_ 'd["id"]')
sleep 1
oldpid=$app_pid
env "${app_env[@]}" "$bin" >> "$work/app-replace.log" 2>&1 &
app_pid=$!
pids+=($app_pid)
for _ in $(seq 150); do kill -0 "$oldpid" 2>/dev/null || break; sleep 0.2; done
check "a new copy replaces the running one (the old one has exited)" bash -c "! kill -0 $oldpid 2>/dev/null"
for _ in $(seq 100); do page_up && break; sleep 0.2; done
check "the old copy stopped cleanly, with its queue saved" bash -c "grep -q 'server stopped' $work/app/log.txt && curl -s $base/api/jobs | grep -q keep.bin"
check "the new copy says what it replaced" grep -q "replacing the running copy (pid $oldpid)" "$work/app-replace.log"
check "the new copy serves the page" page_up
check "the lock file holds the new copy's pid" bash -c "[[ \$(cat $work/app/server.lock) == $app_pid ]]"

# The app used to be called TorBox for PS5: its data folder moves to the new one on the first start.
mkdir -p "$work/old-data" && echo kept > "$work/old-data/realdebrid-token.txt"
env "${app_env[@]}" TORBOX_APP_DIR="$work/new-data" DEBRID_OLD_APP_DIR="$work/old-data" TORBOX_PORT=$((port + 9)) \
    "$bin" >> "$work/app-move.log" 2>&1 &
move_pid=$!
pids+=($move_pid)
for _ in $(seq 50); do curl -s -m 1 "http://127.0.0.1:$((port + 9))/api/status" > /dev/null && break; sleep 0.1; done
check "the old data folder moves to the new name" bash -c "[[ \$(cat $work/new-data/realdebrid-token.txt) == kept && ! -e $work/old-data ]]"
kill $move_pid; wait $move_pid 2>/dev/null || true

post jobs/cancel -d id="$(get jobs | jq_ "[j['id'] for j in d['jobs'] if 'keep.bin' in json.dumps(j)][0]")" > /dev/null

# Another program holds the port: the server takes the next one and says which.
busy=18950
python3 -I -c 'import socket,time; s=socket.socket(); s.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1); s.bind(("0.0.0.0",'$busy')); s.listen(); time.sleep(60)' &
holder=$!
pids+=($holder)
sleep 0.5
env "${app_env[@]}" TORBOX_APP_DIR="$work/busy-data" DEBRID_TILE_ROOT="$work/user-app" TORBOX_PORT=$busy "$bin" >> "$work/app-busy.log" 2>&1 &
busy_pid=$!
pids+=($busy_pid)
for _ in $(seq 50); do curl -s -m 1 "http://127.0.0.1:$((busy + 1))/api/status" > /dev/null && break; sleep 0.1; done
check "a busy port: the next one is used and reported" bash -c "curl -s -m 2 http://127.0.0.1:$((busy + 1))/api/status | grep '\"app\":\"Debrid Manager\"' | grep -q '\"port\":$((busy + 1))'"
tile=$work/user-app/DBMG00001/sce_sys
check "the home-screen app opens the port in use" grep -q "\"deeplinkUri\": \"http://127.0.0.1:$((busy + 1))/\"" "$tile/param.json"
check "the home-screen app has its icon" cmp -s "$tile/icon0.png" "$here/web/icon0.png"
kill $busy_pid $holder; wait $busy_pid $holder 2>/dev/null || true

# Cancel deletes the partial file.
id=$(post download -d kind=url --data-urlencode "url=http://127.0.0.1:$mport/files/$((48 * 1048576))?rate=2000000" \
    --data-urlencode "folder=$work/dl/e" -d name=cancel.bin | jq_ 'd["id"]')
sleep 2
cancel_state() { get jobs | jq_ "[j['state']+' '+str(j['done']) for j in d['jobs'] if j['id']==$id][0]"; }
before=$(cancel_state)
r=$(post jobs/cancel -d id="$id")
for _ in $(seq 50); do [[ $(cancel_state) == cancelled* ]] && break; sleep 0.1; done
after=$(cancel_state)
check "cancel removes partial" bash -c "[[ '$after' == cancelled* ]] && ! ls $work/dl/e/cancel.bin.part* 2>/dev/null"
[[ $after == cancelled* ]] || echo "     before cancel: $before; cancel reply: $r; 5 s later: $after"

# Existing file is not downloaded again.
post download -d kind=url --data-urlencode "url=http://127.0.0.1:$mport/files/5000000" \
    --data-urlencode "folder=$work/dl/c" -d name=norange.bin > /dev/null
wait_jobs 10 || true
check "existing file kept" bash -c "curl -s $base/api/jobs | grep -q 'already there'"

# Auto connections (0), Retry-After + ETag validation, and TorBox stalled CDN link rotation.
r=$(post settings -d connections=0 -d parallel=2)
check "Auto connections (0) accepted" bash -c "grep -q '\"connections\":0' <<<'$r'"
post download -d kind=url --data-urlencode "url=http://127.0.0.1:$mport/files/$((24 * 1048576))?maxconn=2&retry_after=1&etag=v1" \
    --data-urlencode "folder=$work/dl/h" -d name=retry-after.bin > /dev/null
post download -d kind=torrents -d id=103 -d file_id=0 --data-urlencode "folder=$work/dl/h" -d name=stalled-cdn.bin > /dev/null
check "Auto / Retry-After / TorBox CDN rotation finish" wait_jobs 60
check "retry-after.bin content" verify "$work/dl/h/retry-after.bin" $((24 * 1048576))
check "stalled-cdn.bin content" verify "$work/dl/h/stalled-cdn.bin" $((20 * 1048576))
tb_calls=$(curl -s "http://127.0.0.1:$mport/control/stats" | jq_ 'd["tb_requestdl"]["103"]')
check "TorBox rotated stalled CDN link ($tb_calls calls)" test "$tb_calls" -ge 2

# Check /api/log returns telemetry and never leaks credentials or RD direct paths.
check "log endpoint works" bash -c "curl -s '$base/api/log' | grep -q 'rcvbuf='"
check "log has no secrets" bash -c "! curl -s '$base/api/log' | grep -qE 'test-key-0000|rd-test-token|rdfile'"

# HTTP 400 mid-download -> TorBox relink & resume without losing bytes.
post download -d kind=torrents -d id=104 -d file_id=0 --data-urlencode "folder=$work/dl/r400" -d name=http400-rotate.bin > /dev/null
check "HTTP 400 mid-download relinks and finishes" wait_jobs 60
check "http400-rotate.bin content" verify "$work/dl/r400/http400-rotate.bin" $((24 * 1048576))
tb400_calls=$(curl -s "http://127.0.0.1:$mport/control/stats" | jq_ 'd["tb_requestdl"]["104"]')
check "TorBox rotated HTTP 400 link ($tb400_calls calls)" test "$tb400_calls" -ge 2
check "HTTP 400 resume logged" bash -c "curl -s '$base/api/log' | grep -q 'resumed'"

# Probe fallback (Range 0-0 -> 400 falls back to Range 0-1023).
post download -d kind=url --data-urlencode "url=http://127.0.0.1:$mport/files/$((16 * 1048576))?bad_probe_zero=1" \
    --data-urlencode "folder=$work/dl/pf" -d name=probe-fallback.bin > /dev/null
check "probe 0-0 -> 0-1023 fallback finishes" wait_jobs 60
check "probe-fallback.bin content" verify "$work/dl/pf/probe-fallback.bin" $((16 * 1048576))
check "probe fallback logged" bash -c "curl -s '$base/api/log' | grep -q 'retrying with Range 0-1023'"

# HTTP 400 on If-Range -> auto-disable If-Range and succeed.
post download -d kind=url --data-urlencode "url=http://127.0.0.1:$mport/files/$((16 * 1048576))?etag=v1&bad_if_range=1" \
    --data-urlencode "folder=$work/dl/ifr" -d name=bad-if-range.bin > /dev/null
check "bad If-Range download finishes" wait_jobs 60
check "bad-if-range.bin content" verify "$work/dl/ifr/bad-if-range.bin" $((16 * 1048576))
check "bad If-Range auto-disable logged" bash -c "curl -s '$base/api/log' | grep -q 'disabling If-Range'"

# Transient HTTP 200 (no Range) on retry NEVER deletes .part; also verify paused restart preserves progress.
id=$(post download -d kind=url --data-urlencode "url=http://127.0.0.1:$mport/files/$((32 * 1048576))?rate=1500000&tag=keep200" \
    --data-urlencode "folder=$work/dl/k200" -d name=keep-partial.bin | jq_ 'd["id"]')
sleep 2.5
post jobs/pause -d id="$id" > /dev/null
sleep 1.5
kill "$app_pid"; wait "$app_pid" 2>/dev/null || true
start_app
peek_done=$(get jobs | jq_ "[j['done'] for j in d['jobs'] if j['name']=='keep-partial.bin'][0]")
peek_tot=$(get jobs | jq_ "[j['total'] for j in d['jobs'] if j['name']=='keep-partial.bin'][0]")
check "restarted paused job shows partial progress ($peek_done/$peek_tot)" test "$peek_done" -gt 1000000 -a "$peek_tot" -eq $((32 * 1048576))
id=$(get jobs | jq_ "[j['id'] for j in d['jobs'] if j['name']=='keep-partial.bin'][0]")
curl -s "http://127.0.0.1:$mport/control?once_200=keep200" > /dev/null
post jobs/resume -d id="$id" > /dev/null
check "transient HTTP 200 kept partial and recovered" wait_jobs 60
check "keep-partial.bin content" verify "$work/dl/k200/keep-partial.bin" $((32 * 1048576))
check "keeping partial logged" bash -c "curl -s '$base/api/log' | grep -q 'keeping partial'"

# jobs/remove keeps .part and .part.state on disk so re-queuing resumes.
id=$(post download -d kind=url --data-urlencode "url=http://127.0.0.1:$mport/files/$((32 * 1048576))?rate=1500000" \
    --data-urlencode "folder=$work/dl/rem" -d name=remove-keeps.bin | jq_ 'd["id"]')
sleep 2.5
post jobs/pause -d id="$id" > /dev/null
sleep 1.5
rem_done=$(get jobs | jq_ "[j['done'] for j in d['jobs'] if j['id']==$id][0]")
post jobs/remove -d id="$id" > /dev/null
check "jobs/remove keeps partial + state ($rem_done bytes)" bash -c "test -f $work/dl/rem/remove-keeps.bin.part && test -f $work/dl/rem/remove-keeps.bin.part.state && test $rem_done -gt 1000000"
post download -d kind=url --data-urlencode "url=http://127.0.0.1:$mport/files/$((32 * 1048576))?rate=1500000" \
    --data-urlencode "folder=$work/dl/rem" -d name=remove-keeps.bin > /dev/null
check "re-queued job after remove finishes" wait_jobs 60
check "remove-keeps.bin content" verify "$work/dl/rem/remove-keeps.bin" $((32 * 1048576))

# USB sequential sliding-window mode + async writer latency decoupling test.
kill "$app_pid"; wait "$app_pid" 2>/dev/null || true
start_app TORBOX_FORCE_USB_MODE=1 TORBOX_TEST_REJECT_GAPS=1 TORBOX_TEST_WRITE_DELAY_MS=5
post settings -d connections=8 > /dev/null
post download -d kind=url --data-urlencode "url=http://127.0.0.1:$mport/files/$((32 * 1048576))" \
    --data-urlencode "folder=$work/dl/usb" -d name=usb-seq.bin > /dev/null
check "USB sequential download finishes with reject_gaps + write delay" wait_jobs 60
check "usb-seq.bin content" verify "$work/dl/usb/usb-seq.bin" $((32 * 1048576))
check "USB sequential telemetry logged" bash -c "curl -s $base/api/log | grep -q 'usb=seq'"

# Successful-completion cleanup is owned by the server, not an open web page.
check "cleanup: off by default" bash -c "[[ \$(curl -s $base/api/settings | python3 -I -c 'import json,sys; print(json.load(sys.stdin)[\"auto_remove_completed\"])') == False ]]"
old_complete=$(get jobs | jq_ "[j['id'] for j in d['jobs'] if j['name']=='usb-seq.bin'][0]")
post settings -d auto_remove_completed=1 > /dev/null
check "cleanup: preference persisted" grep -q '^auto_remove_completed=1$' "$work/app/settings.txt"
auto_id=$(post download -d kind=url --data-urlencode "url=http://127.0.0.1:$mport/files/1048576" --data-urlencode "folder=$work/dl/autoclean" -d name=keep-file.bin | jq_ 'd["id"]')
check "cleanup: a successful file becomes complete" wait_job "$auto_id" done 20
missing_id=$(fetch "$work/dl/autoclean-missing" old.part1.rar)
check "cleanup: missing parts stay visible" wait_job "$missing_id" done 20
locked_id=$(fetch "$work/dl/autoclean-locked" locked.zip)
check "cleanup: password failure stays visible" wait_job "$locked_id" failed 20
# A successful outer extraction with a locked inner archive is still unfinished postprocessing.
python3 -I - "$here/tests/fixtures/locked.zip" "$work/served/nested-password.zip" <<'PYINNER'
import sys,zipfile
with zipfile.ZipFile(sys.argv[2],"w") as z: z.write(sys.argv[1],"inner.zip")
PYINNER
nested_id=$(fetch "$work/dl/autoclean-nested" nested-password.zip)
check "cleanup: nested extraction warning is a retained failure" wait_job "$nested_id" failed 20
check "cleanup: nested extraction warning is not complete" test "$(job_field "$nested_id" complete)" = False
# Wait without a browser open; the production server tick is responsible for removal.
for _ in $(seq 70); do
    [[ $(job_field "$auto_id" state) == None ]] && break
    sleep 0.5
done
check "cleanup: success removed while files are retained" bash -c "[[ \$(curl -s $base/api/jobs | python3 -I -c 'import json,sys; print(any(j[\"id\"]==$auto_id for j in json.load(sys.stdin)[\"jobs\"]))') == False ]] && test -s $work/dl/autoclean/keep-file.bin"
check "cleanup: enabling does not sweep previous completions" test "$(job_field "$old_complete" state)" = done
check "cleanup: missing set remains ineligible" test "$(job_field "$missing_id" waiting_parts)" = True
check "cleanup: failed password remains" test "$(job_field "$locked_id" needpass)" = True
check "cleanup: nested warning remains after the cleanup interval" test "$(job_field "$nested_id" state)" = failed
post jobs/clear > /dev/null
check "cleanup: clear completed preserves incomplete sets" test "$(job_field "$missing_id" state)" = done
post settings -d auto_remove_completed=0 > /dev/null

check "logout removes key" bash -c "curl -s -H 'X-Debrid-Manager: 1' -X POST $base/api/logout -d provider=torbox | grep -q ok && test ! -e $work/app/torbox-key.txt"
check "list after logout refused" bash -c "curl -s '$base/api/list?kind=torrents' | grep -q 'not logged in'"
check "key not in log" bash -c "! grep -rq test-key-0000 $work/app/log.txt $work/app.log"
post quit -X POST > /dev/null
sleep 1
check "quit stops server" bash -c "! curl -s -m 2 $base/api/status > /dev/null"

# An older version still listening on its old port is stopped through its page before the new server loads the
# queue. It is from before the lock file, so it gets a data folder of its own (and with it, no shared lock).
oldport=18090
TORBOX_APP_DIR=$work/app-old TORBOX_DOWNLOADS=$work/dl TORBOX_ROOTS=$work TORBOX_PORT=$oldport TORBOX_LEGACY_PORT=0 \
    "$bin" >> "$work/app-old.log" 2>&1 &
pids+=($!)
for _ in $(seq 50); do curl -s "http://127.0.0.1:$oldport/api/status" > /dev/null && break; sleep 0.1; done
check "old server up on its port" bash -c "curl -s -m 2 http://127.0.0.1:$oldport/api/status | grep -q providers"
# The new server waits 2.5 s after the old one is gone. A second copy started meanwhile takes over from the
# first: the first stops at once, without loading the queue.
newenv=("${app_env[@]}" TORBOX_LEGACY_PORT=$oldport TORBOX_LEGACY_SETTLE_MS=2500)
env "${newenv[@]}" "$bin" >> "$work/app-legacy-a.log" 2>&1 &
apid=$!
pids+=($apid)
sleep 0.7
t0=$SECONDS
env "${newenv[@]}" "$bin" >> "$work/app.log" 2>&1 &
app_pid=$!
pids+=($app_pid)
for _ in $(seq 100); do kill -0 "$apid" 2>/dev/null || break; sleep 0.1; done
check "second copy during the wait takes over at once ($((SECONDS - t0)) s)" bash -c "! kill -0 $apid 2>/dev/null && test $((SECONDS - t0)) -le 5"
check "the first copy stopped without loading the queue" bash -c "! grep -q 'restored\|job ' $work/app-legacy-a.log && grep -q 'newer copy takes over' $work/app-legacy-a.log"
check "the second copy replaced it" grep -q "replacing the running copy (pid $apid)" "$work/app.log"
for _ in $(seq 100); do page_up && break; sleep 0.2; done
check "new server stopped the old one" bash -c "! curl -s -m 2 http://127.0.0.1:$oldport/api/status > /dev/null"
check "new server answers" page_up
check "stopping the old server was asked" bash -c "grep -q 'older TorBox server answers on port $oldport' $work/app/log.txt"
post quit -X POST > /dev/null
sleep 1
echo "$fails failure(s); work dir $work"
[[ $fails == 0 ]] && rm -rf "$work"
exit $((fails > 0))
