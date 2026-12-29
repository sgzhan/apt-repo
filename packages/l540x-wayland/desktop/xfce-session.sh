# Called by the outer supervisor. Xfce never sees the host display, cookie,
# session bus, user's settings or the socket of native Wayland applications.
prepare_xfce() {
    [[ $xdesk == 0 && $daily == 1 &&
       ( ( $mode == verify && $kind == verify && ( $1 == xfcedaily || ( $1 == combined && -f $R/view/xfce-media ) ||
             ( $1 == zhweb && -f $R/view/https && ! -e $R/view/preview ) ) && $data == "$R/files" ) ||
         ( $mode == window && ( $kind == desktop || $kind == web ) && $data == "$S/workspace" ) ) ]]
    source ./xdesk.sh
    verify_xdesk
    sha256sum --quiet -c bin/{xfce,xfce-node,xfce-shell,xfce-mesa}.sha256
    mkfifo -m600 "$runtime/raise"
    view+=(--ro-bind "$S/bin/xfce-node.so" /kit/xfce-node.so
           --ro-bind "$S/bin/xfce-shell.so" /kit/xfce-shell.so)
}

start_xfce() {
    local name log=/dev/null out=/dev/null
    local -a files=()
    for i in {1..100};do [[ ! -S $runtime/xsession ]] || break;sleep .04;done
    [[ -S $runtime/xsession && ! -L $runtime/xsession && -O $runtime/xsession &&
       -d $data/Documents && ! -L $data/Documents && -O $data/Documents &&
       -d $data/Downloads && ! -L $data/Downloads && -O $data/Downloads ]]
    : >"$runtime/xfce-ready"
    if [[ $kind == verify ]];then
        [[ ( $exercise == xfcedaily || ( $exercise == combined && -f $R/view/xfce-media ) ||
             ( $exercise == zhweb && -f $R/view/https && ! -e $R/view/preview ) ) && $data == "$R/files" ]]
        mkdir -m700 "$R/nested"
        if [[ $exercise == xfcedaily && ${STUDIO_TEST_PALETTE:-0} == 1 ]];then
            sha256sum --quiet -c bin/xfce-colors.sha256
            files+=(--ro-bind "$S/bin/xfce-colors" /kit/xfce-colors)
            touch "$R/nested/palette" "$R/view/palette"
        fi
        files+=(--bind "$R/nested" /proof)
        log="$R/nested/run.log"
        out="$R/nested/run.out"
    else
        files+=(--tmpfs /proof)
    fi
    files+=(--ro-bind /usr /usr --ro-bind "$K/wsi/runtime/usr" /vk/usr
        --ro-bind "$S/bin/xfce-gallium.so" "/kit/gallium/$gallium"
        --ro-bind "$S/bin/xfce-Xwayland" /vk/usr/bin/Xwayland
        --ro-bind "$S/xfce-exit.py" /kit/xfce-exit.py
        --ro-bind "$S/xfce-probe" /kit/xfce-probe --ro-bind "$S/xfce-panel.py" /kit/xfce-panel.py
        --ro-bind "$K/browser/usr/bin/glxinfo.aarch64-linux-gnu" /kit/glxinfo
        --ro-bind "$K/browser/usr/bin/glxgears.aarch64-linux-gnu" /kit/glxgears
        --ro-bind "$K/usr" /kit/usr --ro-bind "$S/cache/icons" /kit/icons
        --ro-bind "$K/browser/usr/share/icons/hicolor/32x32/apps/firefox-esr.png" /kit/firefox.png
        --ro-bind "$S/bin/cube.png" /kit/cube.png --ro-bind "$S/bin/gears.png" /kit/gears.png
        --perms 0700 --dir /work/runtime --ro-bind "$runtime/xsession" /work/runtime/lab
        --bind "$runtime/launch" /work/runtime/launch --bind "$runtime/xfce-ready" /work/xfce-ready
        --bind "$data/Documents" /work/Documents --bind "$data/Downloads" /work/Downloads)
    for name in Firefox TextEditor Console Calculator QtQuick GTK4;do
        files+=(--ro-bind "$S/launch" "/kit/$name")
    done
    if (( video ));then
        files+=(--ro-bind "$S/launch" /kit/LocalVideo
            --ro-bind "$K/player/runtime/usr/share/icons/hicolor/32x32/apps/mpv.png" /kit/movie.png)
    fi
    "${base[@]}" --unshare-net "${files[@]}" -- bash /kit/xfce-probe start \
        7>&- 8>&- 9<"$R/network.bpf" </dev/null >"$out" 2>"$log" &
    xsession_pid=$!
    for i in {1..340};do
        if grep -Fxq XPresent "$runtime/xfce-ready";then return 0;fi
        kill -0 "$server" "$xsession_pid" 2>/dev/null || break
        sleep .06
    done
    echo '独立 Xfce 没有完成初始化，正在关闭临时桌面。' >&2
    if [[ $kind == verify ]];then tail -12 "$log";tail -7 "$R/server.log";fi
    return 1
}

# Check only metadata for this public HTTPS test. The browser process which
# loaded Debian's page must also report WebRender, Wayland and both WebGL APIs.
verify_xfce_web() {
    [[ $kind == verify && $mode == verify && $exercise == zhweb && $data == "$R/files" &&
       -f $R/view/https && ! -e $R/view/preview && ! -e $R/view/xfcedaily ]]
    kill -0 "$server" "$xsession_pid"
    if compgen -G "$R/view/*.png" >/dev/null || compgen -G "$R/view/*.mp4" >/dev/null;then
        echo 'Unexpected image in network test' >&2
        return 1
    fi
    grep -Fq 'XW dedicated socket xsession ready' "$R/server.log"
    [[ $(grep -c '^XW node announced renderD128' "$R/server.log") == 1 ]]
    grep -Fq 'L540 BGRA verified for 24 and 32' "$R/nested/xw.log"
    grep -Fq 'L540 copy GL=OpenGL ES 3.2 B250 renderer=Maleoon 910' "$R/nested/xw.log"
    grep -Fq 'Compositor using XPresent for vsync' "$R/nested/wm.log"
    grep -Fq 'OpenGL renderer string: zink Vulkan 1.2(Maleoon 910' "$R/nested/run.out"
    echo 'Private Xfce and HTTPS Firefox verified'
}
