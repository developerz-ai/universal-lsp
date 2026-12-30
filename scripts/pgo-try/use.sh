set -euxo pipefail
( time docker build --progress=plain -f docker/release.Dockerfile -o "$RUNNER_TEMP/use" . ) > "$RUNNER_TEMP/build.log" 2>&1 || { tail -50 "$RUNNER_TEMP/build.log"; exit 1; }
tail -4 "$RUNNER_TEMP/build.log"; grep -E 'Release profile|warning' "$RUNNER_TEMP/build.log" | sort | uniq -c | sort -rn | head -5
mkdir -p "$OUT"; cp "$RUNNER_TEMP/use/ulsp" "$OUT/ulsp-pgo"
mkdir -p "$RUNNER_TEMP/base" "$RUNNER_TEMP/p"; curl -fsSL https://github.com/developerz-ai/universal-lsp/releases/download/v1.6.0/ulsp-linux-x64.tar.gz | tar -C "$RUNNER_TEMP/base" --strip-components=1 -xzf -
A=$RUNNER_TEMP/base/bin/ulsp; B=$RUNNER_TEMP/use/ulsp; ls -la $A $B; $A --version; $B --version
get() { mkdir -p "$RUNNER_TEMP/p/$1"; curl -fsSL "https://codeload.github.com/$2/tar.gz/$3" | tar -C "$RUNNER_TEMP/p/$1" --strip-components=1 -xzf -; }
get django django/django bb4be85f88aa6535bcebf2cf2f7ea5661d8b45b5
get neovim neovim/neovim fcdf812a063b5e0a827587a0ef82ad69da2164c5
get swift-nio apple/swift-nio f033a1d0689152221d207c59d6be15ba88f18d9d
get tokio tokio-rs/tokio 5b726c6fd0b058af3664fbbfd5fa20a75ebb73be
get zod colinhacks/zod b500a2ee9513
set +x
export XDG_STATE_HOME=$RUNNER_TEMP/s ULSP_NO_UPDATE_CHECK=1
run() { /usr/bin/time -f '%U %S %e %M' -o "$RUNNER_TEMP/t" "$@" >/dev/null 2>&1; cat "$RUNNER_TEMP/t"; }
for p in django neovim swift-nio tokio zod; do cd "$RUNNER_TEMP/p/$p"
  for i in 1 2 3 4 5 6 7; do for v in A B; do eval bin=\$$v; export XDG_CACHE_HOME=$RUNNER_TEMP/c-$v XDG_RUNTIME_DIR=$RUNNER_TEMP/r-$v; rm -rf $XDG_CACHE_HOME; mkdir -p -m 700 $XDG_RUNTIME_DIR
    echo "R $p $v init $(run $bin init)"
    echo "R $p $v explore $(run $bin explore 'how does a request get handled and who calls open')"
    echo "R $p $v search $(run $bin search open)"
  done; done; done > "$OUT/times.txt"
python3 - "$OUT/times.txt" <<'P'
import sys,statistics as s
d={}
for l in open(sys.argv[1]):
    _,p,v,k,u,y,e,m=l.split(); d.setdefault((p,k),{}).setdefault(v,[]).append((float(u),float(y),float(e),int(m)))
for (p,k),x in d.items():
    f=lambda v,i:s.median(r[i] for r in x[v]); print(f"{p:10} {k:8} user {f('A',0):6.2f} -> {f('B',0):6.2f} ({(f('B',0)/max(f('A',0),.001)-1)*100:+5.1f}%)  wall {f('A',2):6.2f} -> {f('B',2):6.2f} ({(f('B',2)/max(f('A',2),.001)-1)*100:+5.1f}%)  peak {f('A',3)//1024} -> {f('B',3)//1024} MB")
P
