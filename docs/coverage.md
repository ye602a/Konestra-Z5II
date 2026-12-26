# C 1.20 符号对照

L 沿用提供方既有实机记录，H 为静态高置信，M 为静态中置信，? 为缺失。本轮没有接入实机。

隔离列计直接调用次数。原厂列与移植列分别来自 28.17 秒、29.72 秒的独立观测，计 CPU0–2 入口命中。时长不同，不能按次数差计算性能。

0 表示没有观察到该入口，— 表示数据或参数不适用。地址按十六进制，长度按字节。指纹列为 SHA-256 的前 12 位，@ 后面是零初始化区引用指令地址。完整指纹见目标清单。

### 平台函数

| 名称 | VA | 级 | 长度 | 隔离 | 原厂 | 移植 | 指纹或引用 | 寄存器参数 |
|---|---|---|---:|---:|---:|---:|---|---|
|rtos.memory.allocate|0x40d3168c|L|64|8|405|423|29c93113ac88|w0 bytes, w1 pool|
|rtos.task.create|0x4018507c|H|256|1|308|311|95efb963a777|x0 descriptor|
|rtos.task.resume|0x401855f8|H|256|1|300|303|7c9ccdcb2a79|w0 task|
|rtos.task.delay|0x40187b18|H|256|1|3702|3935|308c322f69d5|w0 ticks|
|camera.card.open|0x402e6a04|H|96|1|13|24|31db2dde5094|x0 path, w1 flags, w2 mode|
|camera.card.read|0x402e6bd4|H|196|1|0|17|236cb67341d2|w0 fd, x1 buffer, w2 bytes, x3 count-out|
|camera.card.close|0x402e6a64|H|72|1|1|7|4539d2d77cfa|w0 fd|
|camera.card.seek64|0x402e6dfc|H|108|1|0|0|3cf01508992d|w0 fd, x1 offset, w2 origin, x3 position-out|
|camera.menu.page.get|0x403e68ac|H|256|2|6|6|d00b9fd7d6bf|w0 bank, w1 index|
|camera.menu.text.get|0x40339564|H|108|119|0|0|cdd3ed7fe945|w0 language, w1 text, x2 data-out, x3 length-out|
|camera.ui.editor.init|0x40623a20|H|256|1|0|0|80b2b2b5485d|x0 config, x1 page|
|camera.ui.editor.read|0x40625b1c|H|256|3|0|0|340b38114e49|x0 out|
|camera.ui.editor.insert-byte|0x406270bc|H|256|1|0|0|291e8fcbd564|w0 byte|
|camera.ui.editor.delete-byte|0x40625c80|H|256|1|0|0|220ab60acc0c|—|
|camera.ui.editor.hit|0x40627260|H|256|8|0|0|3b976891e0fc|x0 point, x1 row-out, x2 column-out|
|camera.ui.text.measure|0x40329510|H|256|1|0|0|019c2e847096|x0 object, x1 dimensions-out|
|camera.ui.text.align|0x403fe610|H|256|1|0|0|9623d3c83767|x0 object, w1 alignment|
|camera.ui.bounds.get|0x403293ec|H|40|1|0|0|247af50b7192|x0 object, x1 rect-out|
|camera.ui.bounds.set|0x40329388|H|100|1|0|0|185b8d649985|x0 object, x1 rect|
|camera.card.directory.open|0x402e7180|H|80|1|11|11|cc7503cf8ceb|x0 path, x1 handle-out|
|camera.card.directory.next|0x402e7230|H|80|1|0|7|02bd4dca2039|w0 handle, x1 record|
|camera.card.directory.close|0x402e7280|H|72|1|11|11|9be533b158ab|w0 handle|
|camera.card.rename|0x402e6f10|H|80|1|0|0|78d1a0ba438b|x0 old, x1 new|
|camera.card.write|0x402e6c98|H|256|1|1|1|a0785f0934db|w0 fd, x1 buffer, w2 bytes, x3 count-out, x4 optional-null|
|rtos.memory.release|0x40d316cc|L|256|8|10|16|59c16ec56eed|x0 address|
|rtos.mmu.map|0x4016eb68|H|56|1|3|3|b400a574bf5d|x0 va, x1 bytes, x2 pa, w3 attributes|
|rtos.mmu.unmap|0x4016eba0|H|256|1|0|0|5d2350a4de8f|x0 va, x1 bytes|
|rtos.mmu.protect|0x4016eb0c|H|92|1|7|7|4f8a9ea69611|x0 va, x1 bytes, w2 attributes|
|rtos.mmu.context.map|0x40172b88|H|256|1|345|347|3822ecfb5c04|x0 context, x1 va, x2 bytes, x3 pa, w4 attributes, w5 option, w6 cpu|
|rtos.mmu.context.unmap|0x40172380|H|256|1|12|13|91f44638750e|x0 context, x1 va, x2 bytes, w3 option, w4 cpu|
|rtos.mmu.context.protect|0x401731c0|H|256|1|7|11|a88d99ca46ad|x0 context, x1 va, x2 bytes, w3 attributes, w4 option, w5 cpu|
|rtos.mmu.context.walk|0x40172608|H|256|2|3436|3449|df5039b6bb8e|x0 context, x1 va, x2 pte-out, x3 pool-index-out, x4 slot-out, x5 size-out, w6 cpu|
|rtos.mmu.context.translate|0x40173098|H|108|2|3050|3050|c373d768f5b7|x0 context, x1 va, x2 pa-out|
|rtos.mmu.context.attributes|0x40173104|H|188|2|0|5|4e40bcbf2abd|x0 context, x1 va, x2 flags-out|
|rtos.mmu.translate|0x4016eea4|H|256|2|0|0|020046f1386e|x0 va, x1 pa-out|
|rtos.mmu.attributes|0x4016f0f4|H|132|2|0|0|89400ef585ce|x0 va, x1 flags-out|
|rtos.mmu.mapped|0x4016f0bc|H|56|5|12|12|d19868561637|x0 va, x1 bytes|
|rtos.mmu.invalidate|0x4016f178|H|88|2|3|3|edbfbc1b69c6|x0 va, x1 bytes|
|rtos.mmu.invalidate-all|0x4016f1d0|H|20|2|0|5|4c9d3f1c667d|—|
|rtos.irq.register|0x4016c8f4|H|36|2|5|5|68fcf9045c45|x0 descriptor|
|rtos.irq.register-affinity|0x4016c918|H|32|2|204|204|60841b4f19d3|x0 descriptor, w1 mask|
|rtos.irq.unregister|0x4016c938|H|140|3|0|0|f13e134fc22b|x0 descriptor|
|rtos.irq.disable|0x4016c9c4|H|32|5|26|26|caae7f482d96|w0 irq|
|rtos.irq.enable|0x4016c9e4|H|32|5|220|220|8694d8eee5a4|w0 irq|
|rtos.irq.status|0x4016ca04|H|36|42|0|0|12202d511be4|w0 irq, x1 status-out|
|rtos.irq.priority-levels|0x4016ca78|H|24|1|2|2|b9334ce78591|—|
|rtos.irq.limit|0x4016caa8|H|24|1|1|1|3a3708497128|—|
|rtos.irq.priority.get|0x4016cac0|H|100|7|0|0|00cd1a0364e4|w0 irq, x1 level-out|
|rtos.irq.priority.set|0x4016cb24|H|36|5|0|0|83db112f4193|w0 irq, w1 level|
|rtos.irq.trigger.get|0x4016cb48|H|84|12|0|0|f16081893f9e|w0 irq, x1 trigger-out|
|rtos.irq.trigger.set|0x4016cb9c|H|76|10|0|0|76f2d2845ca6|w0 irq, w1 trigger|
|rtos.irq.pending.set|0x4016cc2c|H|68|5|0|0|10f5fd5ff974|w0 irq|
|rtos.irq.pending.clear|0x4016cbe8|H|68|5|0|0|a14318c5630b|w0 irq|
|rtos.irq.pending.is-set|0x4016cc70|H|68|40|0|0|fec127d1b0bb|w0 irq|
|rtos.irq.affinity.set|0x4016cd78|H|76|5|0|0|56a14145e7aa|w0 irq, w1 mask|
|rtos.irq.affinity.get|0x4016cdc4|H|84|7|0|0|8f10ac38820f|w0 irq, x1 mask-byte-out|
|rtos.mutex.create|0x4017f8dc|H|256|1|714|714|fd7e3ec5f067|x0 descriptor|
|rtos.mutex.delete|0x4017fad0|H|256|3|0|0|235b910aef2d|w0 id|
|rtos.mutex.lock|0x4017fd24|H|256|1|4482|4646|9f5de9a1883f|w0 id|
|rtos.mutex.try-lock|0x40180004|H|256|7|0|0|2379a3b62d87|w0 id|
|rtos.mutex.lock-timeout|0x401801f8|H|256|1|585|598|896dbd3dbda6|w0 id, w1 ticks|
|rtos.mutex.unlock|0x401805a4|H|256|3|5063|5240|b23e810fe5b3|w0 id|
|rtos.spinlock.init|0x40173b9c|H|196|2|391|389|7eb3a40edf37|x0 lock|
|rtos.spinlock.try-lock|0x40173c60|H|164|2|0|0|0e53d436c945|x0 lock|
|rtos.spinlock.unlock|0x40173d04|H|256|2|60749|69152|0d3d1e965757|x0 lock|
|rtos.semaphore.create|0x40180e68|H|256|1|208|208|c68774da2062|x0 descriptor|
|rtos.semaphore.delete|0x40181044|H|256|3|0|0|b592b4b9c7c0|w0 id|
|rtos.semaphore.signal|0x40181200|H|256|1|88|101|438377f6b6e4|w0 id|
|rtos.semaphore.signal-irq|0x401813fc|H|256|1|0|0|e8bfcaf2ed71|w0 id|
|rtos.semaphore.wait|0x401815e4|H|256|1|87|100|a0884aa432df|w0 id|
|rtos.semaphore.poll|0x40181778|H|256|2|0|0|2c0482917eb9|w0 id|
|rtos.semaphore.wait-timeout|0x40181898|H|256|2|0|0|621350417616|w0 id, w1 ticks|
|rtos.context.is-irq|0x401834a8|H|40|2|122869|124885|c1b26e3eb23a|—|
|rtos.event.create|0x4017b254|H|256|1|513|513|56bfe120e4a8|x0 descriptor|
|rtos.event.delete|0x4017b420|H|256|3|0|0|f58711dcaaf2|w0 id|
|rtos.event.set|0x4017b5dc|H|256|1|692|716|453f5683611a|w0 id, w1 mask|
|rtos.event.set-irq|0x4017b79c|H|256|1|15409|15521|d82158a23719|w0 id, w1 mask|
|rtos.event.clear-keep|0x4017b95c|H|256|1|16572|16761|34eb94db8b97|w0 id, w1 mask|
|rtos.event.clear-keep-irq|0x4017ba74|H|256|1|0|0|f5ea5cd7242c|w0 id, w1 mask|
|rtos.event.wait|0x4017c040|H|256|1|22953|23469|25972e3bfc47|w0 id, w1 bits, w2 mode, x3 result-out, w4 ticks|

### 数据表

| 名称 | VA | 级 | 长度 | 隔离 | 原厂 | 移植 | 指纹或引用 | 寄存器参数 |
|---|---|---|---:|---:|---:|---:|---|---|
|camera.ui.editor.template|0xa0290ac40|H|96|—|—|—|268fcc080aab|—|
|rtos.irq.controller|0xa04de6120|H|9016|—|—|—|@0x4016c8f4|—|
|rtos.mmu.context|0xa04ded600|H|88|—|—|—|@0x4016eb3c|—|
|camera.menu.page-roots|0xa0341ae10|H|56|—|—|—|@0x403e6884|—|
|camera.locale.font-root|0xa03058ef8|H|8|—|—|—|@0x403394a8|—|
|camera.sensor.table-pointer|0xa04bffc70|H|8|—|—|—|@0x4113ba1c|—|

### 扩展入口与数据

| 名称 | VA | 级 | 长度 | 隔离 | 原厂 | 移植 | 指纹或引用 | 寄存器参数 |
|---|---|---|---:|---:|---:|---:|---|---|
|loader.system-dispatch|0x40d63c94|H|256|0|30|30|0d752ec71422|—|
|boot.legacy-call|0x40d6de54|L|4|0|1|1|905cdb4e7140|—|
|boot.legacy-callee|0x40185d98|H|428|1|4|7|d3787315673c|—|
|boot.drive-probe|0x408cc038|H|36|0|23|34|5893d1dee957|—|
|card.drive-index|0x408d14c8|H|256|0|42|110|a90722804c51|—|
|card.drive-status|0x408d1468|H|96|0|53|156|7f9b9fa23c20|—|
|card.fcb-loop|0x408cdbc4|H|8|0|0|4|17baceecc696|—|
|card.fcb-error|0x408cc080|H|8|0|0|0|f6975821d764|—|
|card.capacity-probe|0x408cd74c|H|36|0|4|4|039bb455279a|—|
|card.capacity-error|0x408cd794|H|8|0|0|0|f6975821d764|—|
|card.unlink|0x402e6f60|H|72|0|0|0|297682945f1c|—|
|card.mkdir|0x402e70f0|H|72|0|3|3|67366cdb8a23|—|
|card.rmdir|0x402e7138|H|72|0|0|0|8f72af3b9305|—|
|card.setattr|0x402e70a0|H|80|0|0|0|aef4995e35d9|—|
|card.format|0x402e73b0|H|256|0|0|0|40f7beeb4cd8|—|
|card.format-mbr|0x402ec668|H|256|0|0|0|7e4605786ea5|—|
|card.resolve|0x408d1270|H|256|0|0|0|b71834e85896|—|
|task.wrapper-create|0x40d32714|H|256|0|308|308|e3128e097974|—|
|task.wrapper-start|0x40d32848|H|256|0|300|300|9951553b91bd|—|
|task.id|0x40182fec|H|256|0|0|0|3c82226120e0|—|
|ui.current-task-probe|0x401865f0|H|8|0|0|0|42810809c128|—|
|menu.navigate|0x403b9d74|H|256|0|0|0|152e6231e504|—|
|menu.apply|0x403b7fa8|H|256|0|0|0|4fbfab6634ca|—|
|gui.current-page|0x403e6fcc|H|256|1|866|901|21bd4f93afbf|—|
|gui.find-row|0x40330e4c|H|256|2|0|0|7817e145f9bd|—|
|gui.row-child|0x4032a700|H|256|2|0|0|ee111dbc3a13|—|
|gui.mark-dirty|0x403fe3cc|H|256|0|0|0|95eaf139913e|—|
|gui.compositor-submit|0x403fca78|H|256|0|0|0|33aa2fdc9c51|—|
|gui.compositor-context|0x403fca14|H|44|0|0|0|d627da717ba4|—|
|gui.lock|0x40d31238|H|256|0|3286|3467|6b0344fea9d9|—|
|gui.unlock|0x40d311e4|H|84|0|3286|3467|0ec352ad54fe|—|
|font.lock|0x402ef020|H|20|0|72|72|b20f641163d9|—|
|font.unlock|0x402ef034|H|40|0|72|72|59a2df883565|—|
|font.select|0x4089464c|H|92|11|0|0|4987033e2cbc|—|
|font.prepare|0x4089511c|H|256|0|0|0|0c60cd6e455e|—|
|font.measure|0x4089feb4|H|256|0|0|0|0d691402df95|—|
|font.set-layout|0x4089f640|H|256|0|0|0|ba517f492dc1|—|
|font.line-probe|0x402f8608|H|4|0|0|0|8a4d52773467|—|
|ui.poll|0x403e24bc|H|256|0|1|1|70e32a379fd9|—|
|ui.wait|0x403e25ec|H|256|0|1|1|47ef70bf0196|—|
|ui.event-group|0x403e6b9c|H|20|0|21|21|d2bdb4bb1aad|—|
|ui.event-set|0x403e6c68|H|32|0|29|29|ff7d4ff24522|—|
|ui.event-wait|0x403e6c88|H|256|0|6|6|fb6cb7de0295|—|
|ui.event-set-native|0x40d30f10|H|256|0|16101|16237|3e12e98e7989|—|
|ptp.tail|0x40803f68|L|4|0|0|0|953318d55a02|—|
|ptp.lookup|0x40803b7c|H|256|0|0|0|738b155ba986|—|
|ptp.session|0x408025cc|H|256|0|0|0|8f2a6c3edfe1|—|
|ptp.operations|0x40362798|H|240|0|0|0|fbc6cca8022e|—|
|ptp.buffer|0x4080414c|L|28|0|0|0|a47639f8a764|—|
|ptp.capacity|0x40804188|H|8|0|0|0|e7faac6675aa|—|
|ptp.header|0x40804230|H|4|3|0|0|835c66662d8a|—|
|ptp.response|0x4080423c|L|256|0|0|0|ebac29fc4e85|—|
|ptp.send-data|0x4080452c|L|256|0|0|0|862666f2c4ff|—|
|rtos.printf|0x40c05710|H|276|3|0|0|11a94f00cf15|—|
|sensor.latch|0x4113ba1c|H|24|0|2|2|027dc44e2e06|—|
|sensor.selector|0x41147d24|H|256|0|0|0|bfc420d8e88a|—|
|ipu.ready|0x40c9ae28|L|64|0|0|0|9befbbeab343|—|
|ipu.submit4|0x40c9a87c|L|64|0|0|0|b3474c3266c7|—|
|ipu.submit8|0x40c9a8c8|L|64|0|0|0|1ce3d6c1b483|—|
|ipu.complete|0x40c9a4b4|L|64|0|0|0|eb144af4816a|—|
|ipu.dma_boot|0x40c9bc90|L|64|0|10|10|d1a333fe6fbb|—|
|ipu.dma_late|0x40c9b940|L|64|0|0|0|509fd98e2fd5|—|
|ipu.reset|0x40c9a694|L|64|0|0|0|20662bda0b18|—|
|ipu.take|0x40c9aae0|L|64|0|0|0|5f5d174c8fbb|—|
|ipu.post|0x40c9ab84|L|64|0|0|0|b0e6c55224a5|—|
|ipu.service|0x40c9a300|L|64|0|1|1|9b3de19dae79|—|
|boot.events|0x43e518c0|H|7128|—|—|—|671e82993c13|—|
|pool.handles|0xa033664e0|H|24|—|—|—|@0x40d31690|—|
|task.registry|0xa03366520|L|8|—|—|—|@0x40d31d40|—|
|card.mount-ready|0xa04c59708|L|4|—|—|—|@0x408d1468|—|
|card.volumes|0xa04c59740|L|224|—|—|—|@0x408d1488|—|
|ptp.session-id|0xa04a1c03c|H|4|—|—|—|@0x408025cc|—|
|ptp.operations-buffer|0xa04a1c8c8|H|512|—|—|—|@0x4080da7c|—|
|menu.setup-descriptor|0xa028cdbc0|H|80|—|—|—|4a34c3f0e698|—|
|menu.setup-header|0x43c06d00|H|272|—|—|—|2c177347ebc8|—|
|menu.setup-rows|0x43c06e10|H|2244|—|—|—|27fa78e5f9e9|—|
|menu.setup-events|0x43c076d8|H|408|—|—|—|381d26f156cc|—|
|menu.navigation-events|0x43c391c8|H|1760|—|—|—|06d636c9f4a2|—|
|menu.text-count|0xa0282251c|H|4|—|—|—|08efea1c0957|—|
|menu.text-pool-root|0xa03058ef0|H|8|—|—|—|@0x40339490|—|
|menu.text-offsets-root|0xa03058f00|H|8|—|—|—|@0x403394c0|—|
|menu.text-attrs-root|0xa03058f08|H|8|—|—|—|@0x403394d8|—|
|gui.mutex|0xa03421ff8|H|16|—|—|—|@0x403fb0ac|—|
|font.engine|0xa02fba110|H|8|—|—|—|@0x402f7710|—|
|font.fallback|0x42c6b32d|H|170765|—|—|—|7a0e540470c4|—|
|menu.text-pools|0x438777c0|H|232|—|—|—|44d25e211f7f|—|
|menu.text-offsets|0x431f84f0|H|232|—|—|—|f27d2604bf1f|—|
|menu.text-attrs|0x4388ce38|H|232|—|—|—|2b55cc2b09f5|—|
|menu.font-sizes|0x42cc44f0|H|96|—|—|—|ff33659feb3b|—|
|menu.fonts|0x42cc4430|H|192|—|—|—|2d31773e4d2a|—|
|gui.page-stack|0xa0341aea8|H|8|—|—|—|@0x403e6ce0|—|
|gui.pool-descriptors|0xa028321d0|H|48|—|—|—|c49381fef989|—|
|menu.locale-index|0xa03058e28|H|4|—|—|—|@0x40338f34|—|
|menu.locale-get|0x40338f84|H|24|3|1|1|90e333058bcb|—|
|menu.locale-set|0x40338f2c|H|88|3|1|1|9b512d2a95a8|—|
|menu.resolve-locale|0x40338f9c|H|176|3|0|0|5615a2fe6daa|—|
|gui.stack-top|0x403f63a4|H|44|0|866|901|f348ab6034fd|—|
|gui.pool-allocate|0x403a2628|H|160|4|0|0|d24c778a9ae0|—|
|gui.row-slot|0x403a280c|H|68|0|0|0|644023b58cd0|—|
|gui.child-slot|0x403a2880|H|64|0|0|0|763ddbe3954a|—|
|gui.row-constructor|0x403b1f28|H|444|0|0|0|d66eb17283e3|—|
|gui.row-init|0x4032a090|H|192|1|0|0|c58a213a2ddf|—|
|gui.row-draw|0x4032a150|H|240|0|0|0|dd5915c071e5|—|
|gui.value-constructor|0x403b2124|H|368|0|0|0|47a6c9252517|—|
|gui.arrow-constructor|0x403b2598|H|240|0|0|0|e7e0e4a5fefb|—|
|gui.title-constructor|0x403de9a8|H|452|0|0|0|053484e8e039|—|
|gui.find-control|0x403a71ac|H|56|0|0|0|6282645da07b|—|
|gui.find-child|0x40515c7c|H|44|0|0|0|3a46775c0c6f|—|
|pool.create|0x4016def0|H|84|1|19|19|c815380c0338|—|
|ui.condition-dispatch|0x4051412c|H|192|6|0|0|3a9821b8c694|—|
|ui.condition-window|0x40514140|H|168|0|0|0|9e4778b08982|—|
|ui.event-index|0x403b7e94|H|176|6|0|0|e38eebac55b2|—|
|ui.wake-reference|0x403e7eec|H|12|0|0|0|270c388a0e3d|—|
|menu.icons|0x4316beb8|H|159360|—|—|—|93299ee6bb25|—|
|menu.icon-root|0xa03058e38|H|8|—|—|—|@0x40339064|—|
|menu.icon-limit|0xa02822518|H|4|—|—|—|08efea1c0957|—|
|menu.icon-bind|0x40339064|H|24|1|1|1|11caa9ec51d3|—|
|menu.icon-get|0x40339094|H|104|7|0|0|713c4d24d0b2|—|
|menu.main-143-descriptor|0xa028d2c10|H|80|—|—|—|0e12da1c3786|—|
|menu.main-143-header|0x43ca78f0|H|272|—|—|—|524b72a6b13f|—|
|menu.main-143-rows|0x43ca7a00|H|308|—|—|—|fd76668cdffe|—|
|menu.main-143-events|0x43ca7b38|H|56|—|—|—|43e5c2f1a673|—|
|menu.main-356-descriptor|0xa028c5380|H|80|—|—|—|9788d2a2832c|—|
|menu.main-356-header|0x43ab1328|H|340|—|—|—|96745f225cb3|—|
|menu.main-356-rows|0x43ab147c|H|308|—|—|—|ba951c268f6b|—|
|menu.main-356-events|0x43ab15b0|H|56|—|—|—|7e06908b5086|—|

### Port 字段

43 个地址别名与 25 个参数合计 68 项，单独列示。字段来源列指向上表名称或约束说明。

| 名称 | 值 | 级 | 来源 |
|---|---|---|---|
|HEAP_ALLOCATE|0x40d3168c|L|rtos.memory.allocate|
|HEAP_RELEASE|0x40d316cc|L|rtos.memory.release|
|TASK_CREATE|0x4018507c|H|rtos.task.create|
|TASK_RESUME|0x401855f8|H|rtos.task.resume|
|TASK_DELAY|0x40187b18|H|rtos.task.delay|
|CARD_OPEN|0x402e6a04|H|camera.card.open|
|CARD_READ|0x402e6bd4|H|camera.card.read|
|CARD_WRITE|0x402e6c98|H|camera.card.write|
|CARD_CLOSE|0x402e6a64|H|camera.card.close|
|CARD_UNLINK|0x402e6f60|H|card.unlink|
|CARD_DIR_OPEN|0x402e7180|H|camera.card.directory.open|
|CARD_DIR_NEXT|0x402e7230|H|camera.card.directory.next|
|CARD_DIR_CLOSE|0x402e7280|H|camera.card.directory.close|
|EVT_CREATE_2ND|1|H|boot.events|
|EVT_INIT_2ND|6|H|boot.events|
|EVT_SHUTDOWN|8|H|boot.events|
|EVT_SHUTDOWN_CANCEL|9|H|boot.events|
|EVT_ALL_APP_READY|18|H|boot.events|
|EVT_APP_READY_SYNC|19|H|boot.events|
|EVT_APP_READY|20|H|boot.events|
|EVT_CARD_MOUNT|25|H|boot.events|
|SETUP_PAGE_ID|663|H|Setup page 663 and descriptor, template row 48 in paired text and event tables.|
|SETUP_DESCRIPTOR|0xa028cdbc0|H|menu.setup-descriptor|
|SETUP_HEADER|0x43c06d00|H|menu.setup-header|
|SETUP_ROWS|0x43c06e10|H|menu.setup-rows|
|SETUP_EVENTS|0x43c076d8|H|menu.setup-events|
|SETUP_STOCK_ROW_COUNT|51|H|Setup page 663 and descriptor, template row 48 in paired text and event tables.|
|SETUP_TEMPLATE_ROW_INDEX|48|H|Setup page 663 and descriptor, template row 48 in paired text and event tables.|
|SETUP_FIRST_TEXT_ID|640|H|Setup page 663 and descriptor, template row 48 in paired text and event tables.|
|SETUP_TEMPLATE_TEXT_ID|901|H|Setup page 663 and descriptor, template row 48 in paired text and event tables.|
|STOCK_TEXT_COUNT|3015|H|29 offset arrays with 3016 offsets and 3015 attribute bytes per language.|
|STOCK_LANGUAGE_COUNT|29|H|29 offset arrays with 3016 offsets and 3015 attribute bytes per language.|
|PAGE_ROOTS|0xa0341ae10|H|camera.menu.page-roots|
|TEXT_COUNT_ADDR|0xa0282251c|H|menu.text-count|
|LOCALE_INDEX_ADDR|0xa03058e28|H|menu.locale-index|
|TEXT_POOL_ROOT|0xa03058ef0|H|menu.text-pool-root|
|FONT_MAP_ROOT|0xa03058ef8|H|camera.locale.font-root|
|TEXT_OFFSETS_ROOT|0xa03058f00|H|menu.text-offsets-root|
|TEXT_ATTR_ROOT|0xa03058f08|H|menu.text-attrs-root|
|MENU_NAV_TABLE|0x43c391c8|H|menu.navigation-events|
|MENU_STAY_SELECTOR|1762|H|menu.navigation-events|
|MENU_BACK_SELECTOR|1763|H|menu.navigation-events|
|MENU_BACK_CALLBACK|0|H|Policy value 0 selects the SDK common no-op, as in z63-c201. No address claimed. Both stock back handlers point to a single RET.|
|MENU_NAVIGATE_GROUP|0x403b7fa8|H|menu.apply|
|GUI_MUTEX|0xa03421ff8|H|gui.mutex|
|GUI_LOCK_FN|0x40d31238|H|gui.lock|
|GUI_UNLOCK_FN|0x40d311e4|H|gui.unlock|
|GUI_CURRENT_PAGE|0x403e6fcc|H|gui.current-page|
|GUI_FIND_ROW|0x40330e4c|H|gui.find-row|
|GUI_ROW_CHILD|0x4032a700|H|gui.row-child|
|GUI_MARK_DIRTY|0x403fe3cc|H|gui.mark-dirty|
|GUI_COMPOSITOR_SUBMIT|0x403fca78|H|gui.compositor-submit|
|GUI_COMPOSITOR_CTX|0x403fca14|H|gui.compositor-context|
|GUI_VALUE_CHILD_ID|19225|H|gui.value-constructor|
|GUI_ARROW_CHILD_ID|19226|H|gui.arrow-constructor|
|GUI_TITLE_CHILD_ID|19231|H|gui.title-constructor|
|GUI_ROW_STRIDE|456|H|gui.pool-descriptors|
|GUI_VALUE_STRIDE|376|H|gui.pool-descriptors|
|FONT_LOCK_FN|0x402ef020|H|font.lock|
|FONT_UNLOCK_FN|0x402ef034|H|font.unlock|
|FONT_ENGINE_PTR|0xa02fba110|H|font.engine|
|FONT_SELECT_FN|0x4089464c|H|font.select|
|FONT_PREPARE_FN|0x4089511c|H|font.prepare|
|FONT_FALLBACK_DATA|0x42c6b32d|H|font.fallback|
|FONT_FALLBACK_BYTES|0x29b0d|H|menu.font-sizes|
|FONT_MEASURE_FN|0x4089feb4|H|font.measure|
|FONT_SET_LAYOUT_FN|0x4089f640|H|font.set-layout|
|PTP_VERSION_CODE|120|H|Version convention C 1.20 -> decimal 120. PTP disabled in this build.|
