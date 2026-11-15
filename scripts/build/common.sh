# Shared by build-bootchain.sh and build-lineage.sh. Sourced, not run.

# Both scripts build the kernel with LLVM 18: the Hoolock 7.2 kernel refuses
# clang older than 17.0.1, and 18 is what our kernel builds are tested with.
LLVM_PATH="${LLVM_PATH:-/usr/lib/llvm-18}"
LLVM_TOOLS="clang ld.lld llvm-ar llvm-nm llvm-objcopy llvm-objdump llvm-strip llvm-readelf"

# apt: install LLVM 18. Ubuntu 24.04 has it; 22.04 does not, so there it comes
# from the LLVM project's own apt repository. Needs root.
install_llvm18() {
  if ! apt-cache policy clang-18 | grep -q 'Candidate: [0-9]'; then
    local codename
    codename="$(. /etc/os-release && echo "$VERSION_CODENAME")"
    install -d -m 0755 /etc/apt/keyrings
    curl -fsSL https://apt.llvm.org/llvm-snapshot.gpg.key -o /etc/apt/keyrings/apt.llvm.org.asc
    echo "deb [signed-by=/etc/apt/keyrings/apt.llvm.org.asc] https://apt.llvm.org/$codename/ llvm-toolchain-$codename-18 main" \
      > /etc/apt/sources.list.d/llvm-18.list
    apt-get update
  fi
  # libclang-rt: the LineageOS kernel build links the kernel's host tools with
  # --rtlib=compiler-rt, which needs LLVM's own runtime library.
  apt-get install -y --no-install-recommends clang-18 lld-18 llvm-18 libclang-rt-18-dev
}

# Collects missing things in $missing; report_missing prints them all and stops.
missing=""
want() { command -v "$1" >/dev/null 2>&1 || missing="$missing\n  $1  ($2)"; }
want_file() { [ -e "$1" ] || missing="$missing\n  $2"; }
want_llvm() {
  local t
  for t in $LLVM_TOOLS; do
    [ -x "$LLVM_PATH/bin/$t" ] || missing="$missing\n  $LLVM_PATH/bin/$t  (apt: clang-18 lld-18 llvm-18)"
  done
  ls "$LLVM_PATH"/lib/clang/*/lib/linux/libclang_rt.builtins-x86_64.a >/dev/null 2>&1 \
    || missing="$missing\n  LLVM runtime library libclang_rt.builtins  (apt: libclang-rt-18-dev)"
}
report_missing() {
  [ -z "$missing" ] && return 0
  printf 'ERROR: missing build dependencies:%b\n' "$missing" >&2
  printf 'ERROR: packages and toolchains are installed by one run as root with STEP_DEPS=1\n' >&2
  exit 1
}
