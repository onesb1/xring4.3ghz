# dijun-freq-unlock

小米 **玄戒 O1（XRing O1，代号 dijun）** 的 CPU 频率上限解锁内核模块，基于 kprobe/kretprobe 在运行时改写 cpufreq 频率表，无需修改任何分区、无需重刷内核。

> 适用于 Android 17 / GKI 6.18 的 dijun，需要 **root**（KernelSU / SukiSU / Magisk 的可加载内核模块）。

## 解锁档位（v15 激进版）

| 核心簇 | 核心 | 原厂末档 | 解锁后末档 | 过渡档 |
|---|---|---|---|---|
| 小核 | cpu0–1 | 1.90 GHz | **2.40 GHz** | 2.00 GHz |
| 能效核 | cpu2–3 | 2.08 GHz | **2.50 GHz** | 2.20 GHz |
| 中核 | cpu4–7 | 3.50 GHz | **3.90 GHz** | 3.50 GHz |
| 超大核 | cpu8–9 | 3.80 GHz | **4.30 GHz** | 4.05 GHz |

过渡档用于避免高频段一档跨越过大（例如 3.79 → 4.30 GHz）；代价是原厂对应位置上的旧档（1603200 / 1718400 / 3196800 / 3792000）被顶掉。

## 为什么需要它

dijun 的 cpufreq 频率表唯一来源是设备树 `opp_table@3`：

- `xr_cpufreq_verify()` 会把 `policy->max` 钳到表内最大有效档——表里没有的频率写了也会被取整回去；
- 更隐蔽的是，core 在调用驱动的 `verify` **之前**就会把请求值压回“上一末档的旧值”，所以只改表末档、或者只抬 `policy->max` 都会失效。

因此本模块同时做两件事：

1. **`kprobe xr_cpufreq_verify.pre`**：在 verify 入口重写 `freq_table` 末两档（过渡档 + 目标档），并把传入的 `cpuinfo.max_freq` / `max` 抬到目标值；
2. **`kretprobe cpufreq_set_policy.ret`**：函数返回后再压一次 `policy->cpuinfo.max_freq` 与 `policy->max`，防止 resolve 阶段取整回去。

全程只改内存中的表与策略值，**不动任何分区**，卸载即恢复。

## 用法

### 方式一：KSU 模块（推荐，开机自启）

```sh
# 直接安装打包好的模块
ksud module install freq_unlock_v15.zip
```

或把 `freq_unlock_v15.zip` 放进 KernelSU/SukiSU 管理器 → 模块 → 安装。

重启后开机自动加载，无需手动干预。

### 方式二：手动加载

```sh
su -c insmod freq_unlock.ko
```

### 验证

```sh
# 各簇当前上限（应看到 2400000 / 2500000 / 3900000 / 4300000）
for p in 0 2 4 8; do
  echo "policy$p: $(cat /sys/devices/system/cpu/cpufreq/policy$p/scaling_max_freq)"
done

# 模块日志
dmesg | grep freq_unlock
```

### 回退

```sh
# 临时
su -c rmmod freq_unlock

# 永久：在管理器里关闭/删除模块后重启
```

## 注意：`scaling_cur_freq` 只是“请求值”

`xr_cpufreq_target()` 无论底层 `eadvfs_set_rate()` 成功与否都返回 0，因此 sysfs 显示 4.3 GHz **不代表硬件真的跑在 4.3 GHz**。实测 4.3 GHz 与 3.79 GHz 的静态计算基准差距仅约 2.8%（理论应约 13%）。

判断是否真正生效请用实际负载下的性能/温度对比，不要只看 Scene 或 sysfs 读数。

## 构建

需要与设备内核匹配的 GKI 编译树（GKI 6.18.21）：

```sh
make KERNEL_DIR=/path/to/gki
```

## 风险

- 4.30 GHz 已超出 X925 官方规格，**超频有风险**：可能触发温控降频、过热、不稳定甚至死机；
- 高频段功耗上升明显，长时间满载请自行监控温度；
- 本模块仅调整 cpufreq 层上限，不修改电压表；实际能否稳在目标频率取决于 OPP/AVS 与芯片体质。

## 兼容性说明

- 已适配机型：dijun（Android 17 / GKI 6.18），B 槽实测通过；
- 不同内核版本的符号偏移可能不同，需重新校准 BTF 偏移；
- 与小米的 `soc_freqcap`（智能限频）可共存：本模块的钩子常驻在 `cpufreq_set_policy` 返回处，会被周期性纠正回目标上限。

## License

MIT
