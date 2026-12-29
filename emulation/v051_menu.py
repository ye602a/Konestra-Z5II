# SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
"""C120 native menu checks via key input and read-only QMP snapshots."""
import time
import boot
from build import ensure
import menu
import menu_replay as stock
import native_menu
import v051


def navigate(trial,q,stats,tail):
    trial.stats,trial.qmp=stats,q
    ensure(trial.key(q,stats,""),"MCU startup")
    case=trial.args.case
    dev=trial.args.profile==v051.DEV
    zh=case=="ux-zh"
    full=case in ("ux","ux-zh")
    neg=case in ("ux-rename","ux-full")
    home,child=stock.MAIN,stock.HELLO
    pages=(11,4,4,2,0,6,9)
    category=0
    hello=False
    state={}
    def tap(key):
        trial.tap(q,stats,key)
        ensure(not trial.failed and not stats.first_error and not stats.stops,"MCU "+key)
        time.sleep(.40)
    def view(name,key,page,row):
        nonlocal state
        if key:
            tap(key)
        step=stock.Step(name,key,page,row,0)
        until=time.monotonic()+20
        retry=time.monotonic()+4
        while True:
            state=native_menu.page_state(q,True)
            actual=state.get("id")
            pos=state.get("selected",0)+state.get("first",0)
            if page in (home,child):
                ids=(list(range(0x7f70,0x7f70+6+dev)) if page==home else
                     [*range(0x7fa0,0x7fa0+pages[category]-1),0x7ff3])
                if (actual==page and pos==row and state["count"]==len(ids) and
                    state.get("rows")==ids and state["depth"]==stock.DEPTH[page] and
                    state["app"]==stock.APPMENU):
                    break
            else:
                match=state
                if page==stock.SETUP and actual==page and trial.language:
                    if state["count"]==42 and state["rows"][:3]==[0x7ffe,14140,14771]:
                        match=dict(state,count=41)
                if hello:
                    # The WLM counter lives in the Dev page. Its label
                    # below is the repaint oracle for that child.
                    ui=match.get("ui",{})
                    if page==stock.SETUP and match["count"]==41:
                        match=dict(match,count=40)
                    if stock.matches(match,step,False) and ui.get("publication")==5 and ui.get("consumed")==1:
                        break
                elif stock.matches(match,step,True):
                    break
            if time.monotonic()>=until or stats.first_error or stats.stops:
                raise ValueError((step,state))
            if time.monotonic()>=retry:
                if (name=="photo" and actual==stock.PREVIEW or
                    key=="right" and page==child and actual==home and pos==category or
                    key=="right" and page==home and actual==stock.SETUP and pos==0 or
                    page in (home,child) and actual==page and
                    ((key=="down" and pos==row-1) or (key=="up" and pos==row+1))):
                    tap(key)
                    retry=time.monotonic()+4
            retry=trial.retry_stock_tab(q,stats,step,state,retry)
            time.sleep(.11)
        print(name,page,row,tail(q),state.get("pointer"),flush=True)
    def texts():
        labels=[trial.native_text(i) for i in state["rows"]]
        print("labels",state["id"],category,labels,flush=True)
        return labels
    def position():
        snap=native_menu.page_state(q,True)
        return tuple(snap[k] for k in ("pointer","descriptor","content","selected","first","scroll"))
    def move(page,target):
        pos=state["selected"]+state["first"]
        while pos!=target:
            down=pos<target
            pos+=1 if down else -1
            view(f"row-{pos}","down" if down else "up",page,pos)
    def enter(n):
        nonlocal category
        move(home,n)
        category=n
        view(f"child-{n}","right",child,0)
    def leave(key="left"):
        if key=="ok":move(child,pages[category]-1)
        view(f"back-{category}",key,home,category)
    def toggle(row,want,saves,label,error=0):
        move(child,row)
        initial=position()
        start=q.words(trial.ux+20,1)[0]
        view(f"toggle-{category}-{row}","ok",child,row)
        end=time.monotonic()+7
        while time.monotonic()<end:
            s=q.words(trial.ux,7)
            if s[5]>start and not s[1]:break
            time.sleep(.1)
        actual=trial.native_text(0x7fa0+row)
        after=position()
        print("in-place",initial,after,actual,s,flush=True)
        ensure(s[:3]==[want,0,error] and s[4]==saves and s[5]>start and
               initial==after and actual==label,"toggle/label/position")
    def slider(enable):
        move(home,4)
        initial=position()
        view("safe-on" if enable else "safe-off","ok",home,4)
        want=("安全模式 开" if enable else "安全模式 关") if zh else ("Safe Mode ON" if enable else "Safe Mode OFF")
        until=time.monotonic()+6
        while time.monotonic()<until:
            label=trial.native_text(0x7f74)
            if label==want:break
            time.sleep(.1)
        rows=menu.ptr(q.words(int(state["descriptor"],16)+16,2))
        icon=q.words(rows+4*44+8,1)[0]
        print("native slider",label,hex(icon),flush=True)
        ensure(label==want and position()==initial and icon==(0x1259 if enable else 0x125b),"SAFE in place")
    for step in trial.plan[:11]:
        view(step.name,step.key,step.page,step.row)
    if case in ("main-eject","main-wake","ux-eject","settings-eject","settings-wake"):
        if case not in ("main-eject","main-wake"):
            enter(2)
            move(child,1)
        until=time.monotonic()+12
        while time.monotonic()<until and not q.words(boot.CTRL+0x7c0,1)[0]:
            time.sleep(.07)
        receipt=q.words(boot.CTRL+0x7c0,6)
        page=state["id"]
        print("resident retirement",receipt,page,flush=True)
        ensure(receipt==[8 if case.endswith("-wake") else 27,0x7d5a,0,1,page,10] and
               native_menu.page_state(q,True)["id"]==page,"resident retirement")
        if page==child:leave()
    else:
        names=(["主体识别","Emulora (Spektra)","拍摄与画面","操控与系统","安全模式 关","关于"] if zh else
               ["Subject AF","Emulora (Spektra)","Shooting & Display","Controls & System","Safe Mode OFF","About"])
        if dev:names.append("开发与测试" if zh else "Dev & Diagnostics")
        ensure(texts()==names,"home rows, locale or Dev isolation")
        print("home verified",len(names),"zh" if zh else "en",flush=True)
        back="返回上级" if zh else "Back"
        if case=="plugins" and dev:
            enter(6)
            ensure(texts()[:2]==["Screen test (Demo)","Hello test 0"],"module binding")
            def demo_snapshot():
                scene=q.words(trial.port+trial.meta["scene_offset"],20)
                metrics=q.words(trial.port+trial.meta["metrics_offset"],8)
                return scene,metrics
            before,initial=demo_snapshot()
            view("start","ok",child,0)
            ensure(texts()[0]=="Pause (Demo)","Demo start")
            until=time.monotonic()+15
            first=None
            while True:
                scene,metrics=demo_snapshot()
                frames=sum(metrics[::4])-sum(initial[::4])
                if (scene[3]>before[3] and not scene[16]&1 and not any(scene[10:14]) and
                    scene[1]==scene[2]==scene[3]==scene[14] and frames==scene[3]-before[3]):
                    if first is None:
                        first=frames
                        print("Demo first",scene,metrics,flush=True)
                    elif frames>first:
                        break
                ensure(time.monotonic()<until,("Demo not presenting",scene,metrics,before,initial))
                time.sleep(.12)
            print("Demo advancing",scene,metrics,tail(q),flush=True)
            ensure(scene[15]>0 and any(metrics[1::4]),"no Demo drawing commands")
            view("pause","ok",child,0)
            ensure(texts()[0]=="Screen test (Demo)","Demo pause")
            paused=demo_snapshot()
            time.sleep(.55)
            ensure(paused==demo_snapshot() and not any(paused[0][10:14]),"Demo kept drawing")
            print("Demo stopped",*paused,flush=True)
            move(child,1)
            view("hello-test","ok",child,1)
            move(child,2)
            view("refresh-dev","ok",child,2)
            ensure(texts()[1]=="Hello test 1","Hello action")
            hello=True
            leave()
        if full or case in ("zsp","strict","stale"):
            enter(0)
            labels=texts()
            ensure(labels[0]==("0 默认飞机" if zh else "0 Default Airplane") and labels[-1]==back and
                   all(labels[i].startswith(str(i)+" ") for i in range(1,9)),"AF slots/back")
            if case in ("zsp","stale"):
                if case=="stale":trial.damage()
                move(child,2)
                view("select","ok",child,2)
                end=time.monotonic()+55
                while time.monotonic()<end:
                    values=q.words(trial.port+trial.meta["subjects"]["diag"],22)
                    if not values[2]:break
                    time.sleep(.12)
                print("selection",values,flush=True)
                ensure(values[1]==1 and values[3] if case=="stale" else values[1:7]==[2,0,0,0,2,1],"KAC1")
                trial.model(q,1 if case=="stale" else 2)
            leave()
        if full:
            enter(1)
            ensure(texts()==["Emulora (Spektra)","物理色彩 / 后续支持" if zh else
                   "Physical color / Coming later","FurryKON / Konestra",back],"color")
            leave("ok")
            enter(2)
            ensure(texts()==(["构图参考线 关","拍照预览色表 关","隐藏创意校准 关",back] if zh else
                   ["Guides OFF","Preview LUT OFF","Hide Creative OFF",back]),"shooting")
            toggle(0,8,1,"构图参考线 2.39:1" if zh else "Guides 2.39:1")
            if zh:
                toggle(0,16,2,"宽幅 65:24")
                toggle(0,24,3,"0.618 比例")
                toggle(0,0,4,"构图参考线 关")
                toggle(0,8,5,"构图参考线 2.39:1")
            toggle(1,12,6 if zh else 2,"拍照预览色表 开" if zh else "Preview LUT ON")
            toggle(2,14,7 if zh else 3,"隐藏创意校准 开" if zh else "Hide Creative ON")
            leave("menu")
        if full or neg:
            enter(3)
            ensure(texts()==["PC 英文输入 关" if zh else "QWERTY Input OFF",back],"system")
            if neg:
                toggle(0,2,0,"Save failed",1)
            else:
                toggle(0,15,8 if zh else 4,"PC 英文输入 开" if zh else "QWERTY Input ON")
            leave()
            if neg:
                enter(2)
                ensure(texts()[2]=="Hide Creative ON","unrelated mode lost")
                leave()
        if zh or case=="slider":
            slider(True)
            slider(False)
            if zh:
                enter(3)
                toggle(0,15,8,"保存失败",1)
                diag=q.words(trial.port+trial.meta["subjects"]["diag"],7)
                print("after SAFE",diag,flush=True)
                ensure(diag[4],"catalogue not revoked")
                leave()
        if full:
            enter(5)
            ensure(texts()==["Konestra for Z5II v0.5.0","Fenestra 开放相机扩展" if zh else
                   "Fenestra Open Camera Base","FurryKON / Emulora (Spektra)",
                   "开源项目 / 共享共建" if zh else "Open Source Non-Profit",
                   "github.com/ye602a/Konestra-Z5II",back],"About")
            leave()
            if dev:
                enter(6)
                labels=texts()
                ensure(len(labels)==9 and labels[-1]==back and
                       labels[3].startswith("2A 调用 " if zh else "2A calls ") and
                       labels[6].startswith("状态位 0x" if zh else "Last mask 0x"),"diagnostics")
                leave()
        ensure(texts()==names,"home changed")
    view("back","left",stock.SETUP,0)
    view("tabs2","menu",stock.TABS,4)
    view("clear","menu",stock.PREVIEW,0)
    time.sleep(.8)


def neutral(trial,q,press,state):
    """Select stock Neutral, verify the RAM writer, turn off via the menu."""
    import hashlib
    import m5a
    ensure(trial.args.profile in v051.UNITS and state["id"]==83,"C120 PC 053")
    dev=trial.args.profile==v051.DEV
    ensure(("ux_preview_stats" in trial.meta["slim"])==dev,"Dev export isolation")
    def u32(addr):
        return q.words(addr,1)[0]
    def u64(addr):
        return menu.ptr(q.words(addr,2))
    def sample(label):
        changes=q.words(trial.ux+28,6)
        applied=sum(changes[2:4])
        if not dev:
            # Only the common engine state exists in the Release Port.
            print("preview",label,"Release",changes,flush=True)
            return applied,None
        calls,matched,mask,control=q.words(trial.ux+0x1914,4)
        print("preview",label,calls,matched,hex(mask),hex(control),changes,flush=True)
        ensure(calls>0 and applied<=matched<=calls,"unreadable Dev counters")
        return applied,(calls,matched,mask)
    def frame():
        # S/F are reused as soon as native submit returns. Avoid combining
        # unrelated parameter fields by sampling the block in one read.
        v=0xa03cca998
        s=u64(v+0x458)
        if not menu.ddr(s):
            return False
        f=u64(s+0xa58)
        if f&7 or not (0xa00000000<=f<0xa3fffd000 or 0xe00000000<=f<0xe3fffd000):
            return False
        record=q.words(f+0x3f0,66)
        if len(record)!=66:return False
        signature=(u32(v+4),record[60]&65535,menu.ptr(record[62:64]),menu.ptr(record[64:66]),
                   record[:20]==q.words(0x43f728fc,20))
        print("frame",hex(f),signature,flush=True)
        return signature==(5,0x3c2,0x43f728e0,0,True)
    def image():
        # Never inspect the device registers. Use the same RAM-only
        # selector as P0 40CA29B4, following the engine 1 object.
        ensure(u32(0xa02fc578c)==1,"P0 not storing to the alternate RAM image")
        ram=u64(0xa028086f8)
        ensure(menu.ddr(ram) and ram<=0xa40000000-0x7000,"invalid engine image")
        buf=m5a.mem(q,ram,0x7000)
        return (b"".join(buf[a:a+64] for a in range(0x3040,0x3340,128))+
                b"".join(buf[a:a+130] for a in range(0x4000,0x418c,132)))
    def digest(data):
        return hashlib.sha256(data).hexdigest()
    def send(key,page,row=None):
        nonlocal state
        def pos(s):
            return s.get("selected",0)+s.get("first",0)
        prev=(state.get("id"),pos(state))
        state=press(key)
        end=time.monotonic()+18
        again=time.monotonic()+4
        while state.get("id")!=page or row is not None and pos(state)!=row:
            ensure(time.monotonic()<end,f"navigation {key}, {page}, {row}, {state.get('id')}")
            if key!="ok" and time.monotonic()>again and (state.get("id"),pos(state))==prev:
                state=press(key)
                again=time.monotonic()+4
            else:
                time.sleep(.1)
                state=native_menu.page_state(q,True)
    def move(page,target):
        for _ in range(16):
            pos=state["selected"]+state["first"]
            if pos==target:return
            send("down" if target>pos else "up",page,pos+1 if target>pos else pos-1)
        raise ValueError("target not visible")
    def receipt(stop):
        until=time.monotonic()+15
        while True:
            r=q.words(boot.CTRL+0x800,32)
            if r[11] or (r[0]==5 if stop else r[0]==3 and r[2]>=8) or time.monotonic()>=until:break
            time.sleep(.15)
        print("Neutral submit",("OFF" if stop else "ON"),r,flush=True)
        ensure(not r[11],f"Neutral fixture or submission error {r[11]}")
        ensure(r[18:21]==[2,2,2] and not r[24] and not any(mask&16 for mask in r[21:24]),
               "interleaved M/T/third jobs caused a LUT upload or missed the probe")
        ensure(not r[11] and r[1]==8 and r[2]>=8 and r[3]&16 and not r[4]&16 and r[5]&16 and
               r[8:10]==[1,2] and r[17]>0,"first/steady/reset/repair mask, lane or upload count")
        if stop:
            ensure(r[0]==5 and r[6]&16 and not r[7]&16 and r[10]==1 and r[14:17]==[2,1,3],
                   "explicit nine-lane restore and three idle submits")
        else:
            ensure(r[0]==3 and r[12]==0 and r[14:16]==[2,0],"sparse steady jobs")
    start=sample("before")
    ensure(start[0]==0 and (not dev or start[1][1]==0),"override outside Neutral")
    move(83,state["rows"].index(0x29a1))
    send("ok",stock.PHOTO)
    send("menu",stock.TABS)
    send("menu",stock.PREVIEW)
    identity=False
    receipt(False)
    for i in range(8):
        time.sleep(.35)
        current=sample("lv"+str(i))
        identity=frame() or identity
        if identity and current[0]==2:break
    ensure(identity and current[0]==2 and (not dev or
           (current[1][0]>start[1][0] and current[1][1]>=18 and
            start[1][2]!=0 and current[1][2]==start[1][2])),"Neutral not applied or rejection lost")
    active=image()
    saved=m5a.mem(q,trial.ux+864+794,794)
    custom=trial.files["FENESTRA/PHOTO.2A"][12:]
    # The first inherited table remains private. Steady Y points to the
    # original matrix and carries no LUT lanes after the first upload.
    base=trial.ux+0x1914-794
    applied=m5a.mem(q,base,794)
    ensure(len(active)==774 and active==custom[20:] and saved[20:]!=active and
           applied==saved[:20]+custom[20:],"Y header or native RAM differs from SD")
    print("Neutral RAM ON",len(active),digest(active),"saved",digest(saved[20:]),flush=True)
    # Leave the PC scene and turn the same switch OFF via native controls.
    state=press("menu")
    end=time.monotonic()+20
    again=time.monotonic()+4
    while state.get("id") not in (stock.TABS,stock.PHOTO):
        ensure(time.monotonic()<end,"return to menu")
        if state.get("id")==stock.PREVIEW and time.monotonic()>=again:
            state=press("menu")
            again=time.monotonic()+4
        else:
            time.sleep(.1)
            state=native_menu.page_state(q,True)
    if state["id"]==stock.PHOTO:send("left",stock.TABS)
    move(stock.TABS,4)
    send("right",stock.SETUP,0)
    send("right",stock.MAIN,0)
    move(stock.MAIN,2)
    send("right",stock.HELLO,0)
    move(stock.HELLO,1)
    ensure(trial.native_text(0x7fa1)=="Preview LUT ON","stale LUT label")
    send("ok",stock.HELLO,1)
    end=time.monotonic()+8
    while time.monotonic()<end and trial.native_text(0x7fa1)!="Preview LUT OFF":
        time.sleep(.12)
    ensure(trial.native_text(0x7fa1)=="Preview LUT OFF" and q.words(trial.ux,3)==[0,0,0],"menu OFF")
    send("left",stock.MAIN,2)
    send("left",stock.SETUP,0)
    send("menu",stock.TABS)
    send("menu",stock.PREVIEW)
    end=time.monotonic()+12
    while time.monotonic()<end and (u32(trial.ux+32) or not u32(trial.ux+48)):
        time.sleep(.2)
    time.sleep(.8)
    receipt(True)
    final=sample("off")
    restored=image()
    residual=sum(a!=b for a,b in zip(restored,saved[20:],strict=True))
    print("Neutral RAM OFF",len(restored),digest(restored),"residual",residual,flush=True)
    # Raw sticky latch resets on OFF. The five-value Dev accessor shows UXP_OFF.
    ensure(not residual and (not dev or final[1][2]==0) and not u32(trial.ux+32) and u32(trial.ux+48),
           "live view table not restored")
