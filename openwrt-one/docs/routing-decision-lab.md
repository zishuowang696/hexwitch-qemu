# OpenWrt 路由决策与核对实验：从 br-lan 到 WAN，包到底怎么走

> 适用对象：OpenWrt / HexWitch Simulator 学习者、固件开发与网络排障人员  
> 实验平台：OpenWrt One（MT7981B）官方镜像，默认 `eth1 = LAN`、`eth0 = WAN`  
> 实验目标：理解二层桥接、三层路由、DNAT/SNAT 的先后顺序，并会用 `ip`、`nft`、`conntrack`、`tcpdump` 核对每一步。

---

## 1. 先建立正确的心智模型

### 1.1 网口硬件型号与默认角色

OpenWrt One 的两个网口并不是同一个 PHY，默认角色和硬件型号如下：

| 逻辑接口 | 默认角色 | 速率/接口 | PHY 硬件型号 | 默认网络配置 |
| --- | --- | --- | --- | --- |
| `eth0` | WAN 口 | 2.5GbE RJ45 | Airoha EN8811H PHY（MDIO `mdio-bus:0f`） | WAN，DHCP，不加入网桥 |
| `eth1` | LAN 口 | 1GbE RJ45 | MediaTek MT7981 内置 PHY（MDIO `mdio-bus:00`） | LAN，加入 `br-lan`，静态 `192.168.1.1/24` |

在 OpenWrt 中核对：

```sh
cat /etc/board.json          # network.lan / network.wan 对应 eth1 / eth0
cat /etc/config/network      # br-lan 的 ports 为 eth1，wan 使用 eth0
ip -o link show              # 查看 eth0/eth1/br-lan 的 MAC 和状态
dmesg | grep -iE 'Airoha EN8811H|MediaTek MT7981 PHY|mtk_soc_eth'
```

典型内核日志：

```text
MediaTek MT7981 PHY mdio-bus:00: TX-VCM SW cal result ...
Airoha EN8811H mdio-bus:0f: MD32 firmware version: 00000000
mtk_soc_eth 15100000.ethernet eth0: PHY [mdio-bus:0f] driver [Airoha EN8811H]
```

注意：WAN 口不属于 `br-lan`，这是官方默认配置，不是模拟器漏配；LAN 口才在网桥里。

OpenWrt One 官方镜像默认配置是：

```text
LAN 主机 192.168.1.100
        │
        ▼
   eth1（LAN 口）
        │ 二层桥接
        ▼
     br-lan  ── 192.168.1.1/24（网关）
        │
        │ 目的 MAC 是网关 / 目的 IP 不是本机
        ▼
   三层路由决策：查路由表 → 选 WAN（eth0）
        │
        │ FORWARD 过滤
        ▼
   POSTROUTING：masquerade / SNAT 改源地址
        │
        ▼
   eth0（WAN 口）→ 外网
```

最容易搞错的一点：

> **普通 LAN → WAN 转发时，SNAT（改源地址）通常发生在路由决策之后，而不是之前。**

完整顺序如下：

```text
1. eth1 收到二层帧
2. 网桥判断：
   - 目的 MAC 是另一台 LAN 主机 → 直接桥转发，不进路由表
   - 目的 MAC 是网关 br-lan → 上送三层
3. PREROUTING（raw / mangle / dstnat）
   - 端口转发、DNAT 在这里改“目的地址”
4. 路由决策（查 main 表 / ip rule）
   - 用（DNAT 之后的）目的 IP 查路由表
   - 目的不是本机 → 标记为 FORWARD，出口选 eth0
5. FORWARD 链（filter / mangle）
   - 防火墙决定允许还是丢弃
6. POSTROUTING
   - masquerade / SNAT 在这里改“源地址”
   - 改成 WAN 口地址，外网才能把回包发回来
7. 邻居子系统 / ARP，从 eth0 发出
```

回程包是另一条路径：

```text
外网 → eth0
  → PREROUTING：conntrack 根据已有连接做反向 NAT（还原目的地址为 192.168.1.100）
  → 路由决策：查路由表，选择 br-lan
  → FORWARD → POSTROUTING → eth1 → LAN 主机
```

---

## 2. 实验前准备

在 OpenWrt 串口或 SSH 中执行：

```sh
# 默认镜像里 ip 是 BusyBox 精简版；想要完整输出建议安装 iproute2
opkg update
opkg install ip-full

# 可选：抓包、conntrack 工具
opkg install tcpdump conntrack
```

> 说明：OpenWrt 默认的 BusyBox `ip` 不支持 `ip -br link`、`ip -d link` 等选项；
> 安装 `ip-full` 后会替换为完整版 `ip`。如果不想安装，也可以用 `ip -o link show`、
> `/sys/class/net/`、`/proc/net/route` 等替代方式。

查看默认网络配置：

```sh
cat /etc/config/network
cat /etc/board.json
```

在 OpenWrt One 默认配置里应能看到：

```text
eth0 = wan（DHCP，不加入网桥）
eth1 = lan 的桥成员，br-lan = 192.168.1.1/24
```

---

## 3. 用 ip 命令逐项核对

### 3.1 核对链路与接口

```sh
ip -o link show
ip -br link
ip addr show
```

重点看：

- `eth0` 是否是 WAN 口；
- `eth1` 是否作为 `br-lan` 的成员；
- `br-lan` 是否有 `192.168.1.1/24`。

核对桥成员：

```sh
ip -o link show master br-lan
ls /sys/class/net/br-lan/brif/
```

如果安装了 bridge 工具，还可以：

```sh
bridge link show
bridge fdb show
```

`bridge fdb show` 用来查看二层转发表；LAN 内主机互访依靠 FDB，不需要查路由表。

### 3.2 核对路由表与策略路由

```sh
ip route show
ip route show table all
ip rule show
```

默认通常能看到：

```text
default via <WAN网关> dev eth0
192.168.1.0/24 dev br-lan scope link src 192.168.1.1
0:      from all lookup local
32766:  from all lookup main
32767:  from all lookup default
```

如果配置了策略路由，某个规则可能指向自定义表：

```sh
ip route show table 100
ip route show table all
```

### 3.3 用 `ip route get` 做单次路由查询

`ip route get` 只做路由查找，不执行防火墙/NAT 规则：

```sh
# 查去公网地址会走哪个出口
ip route get 8.8.8.8

# 查去 LAN 内另一台主机会走哪个接口
ip route get 192.168.1.50

# 完整版 iproute2 可指定源地址和入接口
ip route get 8.8.8.8 from 192.168.1.100 iif br-lan
```

预期结果：

```text
8.8.8.8 via <WAN网关> dev eth0 src <WAN地址>
192.168.1.50 dev br-lan src 192.168.1.1
```

注意两个坑：

1. **`ip route get` 不经过 nftables/iptables**。  
   它只能告诉你在当前路由表和 `ip rule` 下，这个目的地址会选哪个出口，不能证明防火墙允许转发。
2. **SNAT 后的源地址不要靠 `ip route get` 反推**。  
   普通 masquerade 是在 `POSTROUTING` 改源地址，路由查找在此之前已完成。
   要观察真正的源地址变化，用 `tcpdump` 或 conntrack/nft trace。

### 3.4 核对邻居表

```sh
ip neigh show
ip neigh show dev br-lan
ip neigh show dev eth0
```

LAN 主机访问网关前会先解析 `192.168.1.1` 的 MAC；WAN 口需要解析上游网关的 MAC。  
如果 `ip neigh show` 是 `FAILED`/`INCOMPLETE`，跨网段转发不可能成功。

### 3.5 核对 NAT / 防火墙规则

```sh
fw4 print                 # 查看 OpenWrt firewall4 生成的规则
nft list ruleset          # 查看当前 nftables 规则
nft list tables           # 确认 inet fw4 表是否存在
```

如果 `nft list tables` 是空的，先检查防火墙服务：

```sh
/etc/init.d/firewall status
fw4 reload
```

端口转发（DNAT）通常在 `PREROUTING` / `dstnat` 链；  
WAN 出口 masquerade 通常在 `POSTROUTING` / `srcnat` 链。  
不要在 `ip route get` 里寻找 NAT 规则，它不在路由表里。

### 3.6 核对 conntrack

```sh
conntrack -L                 # 安装 conntrack 后
cat /proc/net/nf_conntrack   # 没有 conntrack 命令时
```

一条 LAN 主机访问外网的连接会看到类似：

```text
src=192.168.1.100 dst=8.8.8.8 ...
src=8.8.8.8 dst=<WAN地址> ...
```

回程包能回到 LAN 主机，是因为 conntrack 记住了这条连接并做反向 NAT。

### 3.7 用 tcpdump 看真实转发

分别在两个接口抓 ICMP：

```sh
# 终端 1：LAN 侧
tcpdump -i br-lan -nn -e icmp

# 终端 2：WAN 侧
tcpdump -i eth0 -nn -e icmp
```

从 LAN 主机 `ping 8.8.8.8`：

- `br-lan` 上看到：源 IP 还是 `192.168.1.100`，目的 IP 是 `8.8.8.8`；
- `eth0` 上看到：源 IP 已变成 WAN 口地址（masquerade/SNAT），目的 IP 仍是 `8.8.8.8`。

这就是“先路由选 WAN，再在 POSTROUTING 改源地址”的直接证据。

### 3.8 用 nft trace 看包完整经过的钩子（实验用）

```sh
# 终端 1：监听跟踪事件
nft monitor trace

# 终端 2：临时给进入 PREROUTING 的包加 trace（仅实验环境）
nft add rule inet fw4 prerouting meta nftrace set 1
# 从 LAN 主机触发一次访问后，删除该临时规则
nft -a list chain inet fw4 prerouting
nft delete rule inet fw4 prerouting handle <handle>
```

trace 会按顺序显示 `prerouting` → `forward` → `postrouting` 等经过点。  
注意：不要把 trace 规则留在生产路由器上，会放大日志和 CPU 开销。

---

## 4. 三个实验，逐层验证

### 实验 A：LAN 内互访，不走路由表

从 `192.168.1.100` 访问 `192.168.1.50`：

```sh
ip route get 192.168.1.50
bridge fdb show | grep 192.168.1.50
```

预期：`ip route get` 显示 `dev br-lan`，但实际二层帧由 FDB 直接转发，不进入三层 FORWARD/SNAT。

### 实验 B：LAN → WAN，走路由 + SNAT

```sh
ip route get 8.8.8.8
tcpdump -i br-lan -nn icmp
tcpdump -i eth0 -nn icmp
```

验证源 IP 在 `br-lan` 与 `eth0` 上是否不同。

### 实验 C：端口转发 DNAT 的顺序

把 WAN 的 8080 端口转发到 LAN 主机 `192.168.1.50:80`：

```sh
# 规则示例（实际以 firewall4 配置为准）
nft list ruleset | grep -A5 -B2 dnat
```

从外网访问 WAN_IP:8080：

- `PREROUTING` 的 DNAT 先把目的地址改成 `192.168.1.50`；
- 路由决策使用 `192.168.1.50`，选择 `br-lan`；
- 这说明 **DNAT 在路由决策之前**；
- 回程再由 conntrack 反向改回 WAN_IP:8080。

---

## 5. 命令速查表

| 目的 | 命令 |
| --- | --- |
| 看接口/桥/地址 | `ip -o link show`、`ip addr show`、`ip -o link show master br-lan` |
| 看桥成员/二层转发表 | `ls /sys/class/net/br-lan/brif/`、`bridge link show`、`bridge fdb show` |
| 看路由表 | `ip route show`、`ip route show table all` |
| 看策略路由 | `ip rule show` |
| 查单个目的地出口 | `ip route get 8.8.8.8` |
| 指定源/入接口查路由 | `ip route get 8.8.8.8 from 192.168.1.100 iif br-lan` |
| 看 ARP/邻居 | `ip neigh show` |
| 看 NAT/过滤 | `fw4 print`、`nft list ruleset` |
| 看连接跟踪 | `conntrack -L` 或 `cat /proc/net/nf_conntrack` |
| 看真实源地址变化 | `tcpdump -i br-lan -nn icmp` 与 `tcpdump -i eth0 -nn icmp` |
| 跟踪钩子路径 | `nft monitor trace` + 临时 `meta nftrace set 1` |

---

## 6. 常见误区

1. **“先改源地址再查路由”**：普通 LAN → WAN 转发不是这个顺序。  
   先根据目的 IP 查路由选 WAN，再在 `POSTROUTING` 做 SNAT；只有当源地址影响路由（策略路由）时才会在 NAT 后重新查路由。
2. **用 `ip route get` 判断能否上网**：它不执行防火墙和 NAT；路由可达不代表防火墙放行、也不代表 SNAT 正确。
3. **把 LAN 内互访当成路由转发**：同网桥内是二层转发，查 FDB 不查路由表。
4. **BusyBox `ip` 看不到完整信息**：需要 `opkg install ip-full`，否则 `-br`、`-d` 等参数直接报用法错误。
5. **HexWitch Simulator 当前版本注意**：官方镜像可以正常启动并检查 `eth0/eth1`、`br-lan` 配置和路由表；当前模拟器尚未接入主机侧网络数据面，因此实际跨网口转发/抓包实验需要在真机或接入网络后端（TAP/user-net）的版本上完成。

---

## 7. 小结

记住这一条主线：

```text
LAN → 二层桥接（目的 MAC 是网关才上三层）
    → PREROUTING（DNAT 可改目的地址）
    → 路由决策（用目的地址查表选出口）
    → FORWARD（防火墙过滤）
    → POSTROUTING（masquerade/SNAT 改源地址）
    → WAN 出口
```

核对时分别用：

- `ip link` / `ip addr`：看接口和桥；
- `ip route show` / `ip rule show`：看路由表和策略；
- `ip route get`：看单次路由选择（不含防火墙/NAT）；
- `fw4 print` / `nft list ruleset`：看 NAT/过滤；
- `conntrack`：看连接跟踪；
- `tcpdump`：看真实包上的源/目的地址变化；
- `nft monitor trace`：看包经过哪些钩子。

这样就能把“看起来能通”和“实际怎么走”区分开，排障时不会再猜。
