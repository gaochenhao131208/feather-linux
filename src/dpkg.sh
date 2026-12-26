#!/bin/sh
# dpkg - Feather Linux mini dpkg (dpkg-lite 0.1)
#
# A small subset of Debian's dpkg built on BusyBox tools (ar, tar, gzip, xz,
# bzip2) plus a tiny static zstdcat helper for zstd-compressed .deb files.
#
# Supported:
#   dpkg -i <package.deb>...   install / upgrade packages
#   dpkg -r <package>...       remove installed packages
#   dpkg -l [pattern]          list installed packages
#   dpkg -s <package>          show package status / control fields
#   dpkg -L <package>          list files installed by a package
#   dpkg -c <package.deb>      list files inside a .deb without installing
#   dpkg -h | --version
#
# Database: /var/lib/dpkg/status + /var/lib/dpkg/info/<pkg>.list
# (lives in RAM like the rest of the root filesystem; not persistent)

DPKG_ADMIN=/var/lib/dpkg
STATUS=$DPKG_ADMIN/status
INFO=$DPKG_ADMIN/info

usage() {
    cat <<'EOF'
Usage: dpkg -i <package.deb>...   install packages
       dpkg -r <package>...      remove installed packages
       dpkg -l [pattern]         list installed packages
       dpkg -s <package>         show status of a package
       dpkg -L <package>         list files of an installed package
       dpkg -c <package.deb>     list contents of a .deb file
       dpkg -h | --version
EOF
}

init_db() {
    mkdir -p "$INFO"
    [ -f "$STATUS" ] || : > "$STATUS"
}

field() { # field NAME < control
    awk -v k="$1: " 'index($0,k)==1 { s=substr($0,length(k)+1); sub(/\r$/,"",s); print s; exit }'
}

is_installed() {
    awk -v p="$1" '
        BEGIN { name=""; found=0 }
        {
            if ($0 == "") { if (name == p) { found=1; exit 0 } name=""; next }
            if (index($0, "Package: ") == 1) name = substr($0, 10)
        }
        END { if (!found && name == p) exit 0; exit (found ? 0 : 1) }
    ' "$STATUS"
}

get_stanza() { # pkg
    awk -v p="$1" '
        BEGIN { name=""; buf=""; found=0 }
        {
            if ($0 == "") {
                if (name == p) { printf "%s", buf; found=1; exit 0 }
                buf=""; name=""; next
            }
            buf = buf $0 "\n"
            if (index($0, "Package: ") == 1) name = substr($0, 10)
        }
        END {
            if (!found && name == p) { printf "%s", buf; exit 0 }
            exit (found ? 0 : 1)
        }
    ' "$STATUS"
}

decompress() {
    case "$1" in
        *.gz)   gzip -dc "$1" ;;
        *.xz)   xz -dc "$1" ;;
        *.lzma) lzma -dc "$1" ;;
        *.bz2)  bzip2 -dc "$1" ;;
        *.zst)  zstdcat "$1" ;;
        *.tar)  cat "$1" ;;
        *) echo "dpkg: unsupported archive compression: $1" >&2; return 1 ;;
    esac
}

remove_pkg() { # pkg - delete files + database entry (no output)
    _pkg="$1"
    _list="$INFO/$_pkg.list"
    if [ -f "$_list" ]; then
        sort -r "$_list" | while IFS= read -r _f; do
            [ -n "$_f" ] || continue
            case "$_f" in
                */) rmdir "/$_f" 2>/dev/null ;;
                *)  rm -f "/$_f" 2>/dev/null ;;
            esac
        done
        rm -f "$_list"
    fi
    if is_installed "$_pkg"; then
        awk -v p="$_pkg" '
            BEGIN { skip=0; name=""; out="" }
            {
                if ($0 == "") {
                    if (!skip) out = out "\n"
                    skip = 0; name = ""; next
                }
                if (index($0, "Package: ") == 1) {
                    name = substr($0, 10)
                    if (name == p) skip = 1
                }
                if (!skip) out = out $0 "\n"
            }
            END { printf "%s", out }
        ' "$STATUS" > "$STATUS.tmp" && mv "$STATUS.tmp" "$STATUS"
    fi
}

install_deb() { # file.deb
    _deb="$1"
    if [ ! -f "$_deb" ]; then
        echo "dpkg: cannot access archive '$_deb': No such file or directory" >&2
        return 1
    fi
    _tmp=$(mktemp -d /tmp/dpkg.XXXXXX) || return 1
    cp "$_deb" "$_tmp/pkg.deb" || { rm -rf "$_tmp"; return 1; }

    if ! ( cd "$_tmp" && ar x pkg.deb ) 2>/dev/null; then
        echo "dpkg: '$_deb' is not a Debian archive" >&2
        rm -rf "$_tmp"; return 1
    fi
    _ctrl=$(ls "$_tmp"/control.tar* 2>/dev/null | head -n 1)
    _data=$(ls "$_tmp"/data.tar* 2>/dev/null | head -n 1)
    if [ -z "$_ctrl" ] || [ -z "$_data" ]; then
        echo "dpkg: '$_deb' is not a Debian format package" >&2
        rm -rf "$_tmp"; return 1
    fi

    mkdir -p "$_tmp/ctrl"
    if ! decompress "$_ctrl" | tar -xf - -C "$_tmp/ctrl" 2>/dev/null || [ ! -f "$_tmp/ctrl/control" ]; then
        echo "dpkg: error processing archive $_deb: corrupt control archive" >&2
        rm -rf "$_tmp"; return 1
    fi
    _control="$_tmp/ctrl/control"

    _pkg=$(field Package < "$_control")
    _ver=$(field Version < "$_control")
    _arch=$(field Architecture < "$_control")
    if [ -z "$_pkg" ]; then
        echo "dpkg: error: control file has no Package field" >&2
        rm -rf "$_tmp"; return 1
    fi
    [ -n "$_ver" ] || _ver="0"
    [ -n "$_arch" ] || _arch="all"

    # dependency notice (not enforced: there is no dependency resolver here)
    _deps=$(field Depends < "$_control")
    if [ -n "$_deps" ]; then
        echo "$_deps" | tr ',' '\n' | while IFS= read -r _d; do
            _d=$(echo "$_d" | sed 's/(.*//; s/^ *//; s/ *$//; s/|.*//; s/:.*//; s/^ *//; s/ *$//')
            [ -n "$_d" ] || continue
            is_installed "$_d" || echo "dpkg: warning: dependency '$_d' is not installed (continuing)" >&2
        done
    fi

    if is_installed "$_pkg"; then
        echo "dpkg: $_pkg is already installed - replacing it"
        remove_pkg "$_pkg"
    fi

    if [ -f "$_tmp/ctrl/preinst" ]; then
        chmod +x "$_tmp/ctrl/preinst" 2>/dev/null
        "$_tmp/ctrl/preinst" install || echo "dpkg: warning: preinst script for $_pkg failed" >&2
    fi

    echo "Unpacking $_pkg ($_ver) ..."
    decompress "$_data" | tar -tf - 2>/dev/null | sed 's#^\./##' | grep -v '^$' > "$_tmp/filelist"

    if ! decompress "$_data" | tar -xf - -C / 2>/dev/null; then
        echo "dpkg: error processing archive $_deb: failed to extract data archive" >&2
        rm -rf "$_tmp"; return 1
    fi

    cp "$_tmp/filelist" "$INFO/$_pkg.list"

    {
        awk '1; /^Package: / { print "Status: install ok installed" }' "$_control"
        echo ""
    } >> "$STATUS"

    echo "Setting up $_pkg ($_ver) ..."
    if [ -f "$_tmp/ctrl/postinst" ]; then
        chmod +x "$_tmp/ctrl/postinst" 2>/dev/null
        "$_tmp/ctrl/postinst" configure || echo "dpkg: warning: postinst script for $_pkg failed" >&2
    fi
    echo "$_pkg ($_ver) installed."
    rm -rf "$_tmp"
    return 0
}

remove_cmd() { # pkg
    _pkg="$1"
    if ! is_installed "$_pkg"; then
        echo "dpkg: warning: ignoring request to remove $_pkg which isn't installed" >&2
        return 1
    fi
    echo "Removing $_pkg ..."
    remove_pkg "$_pkg"
    echo "$_pkg removed."
    return 0
}

list_cmd() { # [pattern]
    _pat="${1:-}"
    printf 'Desired=Unknown/Install/Remove/Purge/Hold\n'
    printf '| Status=Not/Inst/Conf-files/Unpacked/halF-conf/Half-inst/trig-aWait/Trig-pend\n'
    printf '|/ Err?=(none)/Reinst-required (Status,Err: uppercase=bad)\n'
    printf '||/ %-16s %-14s %-8s %s\n' Name Version Architecture Description
    printf '+++-================-==============-========-===============================\n'
    awk -v pat="$_pat" '
        function flush() {
            if (have && (pat == "" || index(tolower(name), tolower(pat)) > 0))
                printf "ii  %-16s %-14s %-8s %s\n", name, ver, arch, desc
        }
        {
            if ($0 == "") { flush(); name=ver=arch=desc=""; have=0; next }
            if (index($0, "Package: ") == 1) { name = substr($0, 10); have=1 }
            else if (index($0, "Version: ") == 1) { ver = substr($0, 10); sub(/\r$/,"",ver) }
            else if (index($0, "Architecture: ") == 1) { arch = substr($0, 15); sub(/\r$/,"",arch) }
            else if (index($0, "Description: ") == 1) { desc = substr($0, 14); sub(/\r$/,"",desc) }
        }
        END { flush() }
    ' "$STATUS"
}

files_cmd() { # pkg
    _list="$INFO/$1.list"
    if [ ! -f "$_list" ]; then
        echo "dpkg: package '$1' is not installed" >&2
        return 1
    fi
    sed 's#^#/#' "$_list"
}

contents_cmd() { # file.deb
    _deb="$1"
    if [ ! -f "$_deb" ]; then
        echo "dpkg: cannot access archive '$_deb': No such file or directory" >&2
        return 1
    fi
    _tmp=$(mktemp -d /tmp/dpkg.XXXXXX) || return 1
    cp "$_deb" "$_tmp/pkg.deb"
    if ! ( cd "$_tmp" && ar x pkg.deb ) 2>/dev/null; then
        echo "dpkg: '$_deb' is not a Debian archive" >&2
        rm -rf "$_tmp"; return 1
    fi
    _data=$(ls "$_tmp"/data.tar* 2>/dev/null | head -n 1)
    if [ -z "$_data" ]; then
        echo "dpkg: no data archive in $_deb" >&2
        rm -rf "$_tmp"; return 1
    fi
    decompress "$_data" | tar -tvf - 2>/dev/null
    rm -rf "$_tmp"
    return 0
}

init_db
[ $# -ge 1 ] || { usage; exit 2; }

cmd="$1"; shift
case "$cmd" in
    -i|--install)
        [ $# -ge 1 ] || { usage; exit 2; }
        rc=0
        for f in "$@"; do install_deb "$f" || rc=1; done
        exit $rc ;;
    -r|--remove|--purge)
        [ $# -ge 1 ] || { usage; exit 2; }
        rc=0
        for p in "$@"; do remove_cmd "$p" || rc=1; done
        exit $rc ;;
    -l|--list)
        list_cmd "${1:-}"
        exit 0 ;;
    -s|--status)
        [ $# -ge 1 ] || { usage; exit 2; }
        if get_stanza "$1"; then exit 0; fi
        echo "dpkg-query: package '$1' is not installed" >&2
        exit 1 ;;
    -L|--listfiles)
        [ $# -ge 1 ] || { usage; exit 2; }
        files_cmd "$1"; exit $? ;;
    -c|--contents)
        [ $# -ge 1 ] || { usage; exit 2; }
        contents_cmd "$1"; exit $? ;;
    -h|--help)
        usage; exit 0 ;;
    --version)
        echo "Debian dpkg-lite 0.1 (Feather Linux) - BusyBox ar/tar based mini dpkg"
        exit 0 ;;
    *)
        usage; exit 2 ;;
esac