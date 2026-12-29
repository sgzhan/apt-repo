# Sourced only by --offscreen. The child has no route, primary DRM node or host display.
[[ $kind == verify && $exercise == xfcedaily && $mode == verify && $data == "$R/files" ]]
grep -Fq 'GL renderer: Maleoon 910' "$R/server.log"
[[ $(grep -c 'egl=17280 dpu=8640 format=XR24 fbo=complete' "$R/server.log") == 2 ]]
grep -Fq 'dimensions:    2160x1440 pixels' "$R/nested/run.out"
grep -Fq 'OpenGL renderer string: zink Vulkan 1.2(Maleoon 910' "$R/nested/run.out"
grep -Fq 'L540 copy GL=OpenGL ES 3.2 B250 renderer=Maleoon 910' "$R/nested/xw.log"
grep -Fq 'Compositor using XPresent for vsync' "$R/nested/wm.log"
n=${L540X_REPORTS:-1}
[[ $n =~ ^([1-9]|1[0-2])$ ]]
for ((i=1;i<=n;i++));do
    start info
    wait "$pid"
    for expected in 'Private runtime glibc 2.41' 'Window Protocol / wayland' 'Compositing / WebRender' \
        'WebGL 1 Driver Renderer / HUAWEI -- Maleoon 910' 'WebGL 2 Driver Renderer / HUAWEI -- Maleoon 910';do
        grep -Fxq "$expected" "$R/info.out"
    done
    mv "$R/info.out" "$R/graphics-$i.out"
    mv "$R/info.log" "$R/graphics-$i.log"
    echo "Cold start $i passed"
done
open_app firefox
open_app editor
open_app qt
for i in {1..150};do
    if [[ $(grep -c 'imported size 1024 x 1024 format 34325241 planes 1' "$R/firefox.log" || :) -ge 10 ]] &&
       grep -Fq 'drawing HUAWEI | Maleoon 910 | OpenGL ES 3.2 B250' "$R/editor.log" &&
       grep -Eq 'GL_RENDERER: +Maleoon 910' "$R/qt.log";then break;fi
    sleep .1
done
(( i <= 150 ))
kill -0 "$server" "$xsession_pid" "${active[@]}"
echo "WebGL DMA-BUF imports=$(grep -c 'imported size 1024 x 1024 format 34325241 planes 1' "$R/firefox.log")"
# Use the actual panel->supervisor->shell logout path. No input injection.
printf z >&8
if next_action 1;then exit 7;fi
wait "$server"
grep -E 'L540 private (target|renders=)' "$R/server.log"
grep -Eq 'L540 private renders=[1-9][0-9]+' "$R/server.log"
grep -E 'L540 marker pixels slot0=[1-9][0-9]+ slot1=[1-9][0-9]+ mismatch=0$' "$R/server.log"
grep -Fq 'L540 targets released' "$R/server.log"
echo "Isolated 2160x1440 Weston, XPresent, Firefox, GTK, Qt and logout verified"
