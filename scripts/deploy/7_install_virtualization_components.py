#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""安装虚拟化组件（libvirt, qemu, memlink, SMAP, UBTurbo, mempooling, ub-dma, VirtAgent, OpenStack插件）"""

import sys
import shlex
import yaml
from common import ssh_connect, exec_cmd

def run_cmd(client, cmd, proxy=None):
    """执行带代理前缀的命令，返回布尔值（True=成功，False=失败）"""
    prefix = ""
    if proxy:
        safe_proxy = shlex.quote(proxy)
        prefix = f"export http_proxy={safe_proxy} && export https_proxy={safe_proxy} && "
    full_cmd = prefix + cmd
    exit_code, _, err = exec_cmd(client, full_cmd, use_login_shell=False)
    if exit_code != 0:
        print(f"  命令失败: {cmd}\n  错误: {err}")
        return False
    return True

def find_and_install_rpm(client, base_dir, pattern, extra_opts=""):
    """
    在 base_dir 下递归查找匹配 pattern 的第一个 rpm 并安装。
    使用 cd 进入 base_dir 再 find，避免路径引号问题。
    """
    safe_base = shlex.quote(base_dir)
    # 进入 base_dir，查找相对路径并去除开头的 ./
    find_cmd = f"cd {safe_base} && find . -type f -name {pattern} 2>/dev/null | head -1 | sed 's|^\\./||'"
    exit_code, rel_path, _ = exec_cmd(client, find_cmd, use_login_shell=False)
    if not rel_path:
        # 调试输出：列出 base_dir 下所有文件（前20个）
        ls_cmd = f"find {safe_base} -type f 2>/dev/null | head -20"
        exit_code2, ls_out, _ = exec_cmd(client, ls_cmd, use_login_shell=False)
        if ls_out:
            print(f"    {base_dir} 下文件列表:\n{ls_out}")
        else:
            print(f"    无法列出 {base_dir} 下的文件")
        return False
    full_path = f"{base_dir}/{rel_path}"
    safe_rpm = shlex.quote(full_path)
    install_cmd = f"rpm -ivh {safe_rpm} {extra_opts}"
    exit_code, _, err = exec_cmd(client, install_cmd, use_login_shell=False)
    if exit_code != 0:
        print(f"  安装失败 {full_path}: {err}")
        return False
    print(f"  安装成功: {full_path}")
    return True

def step1_update_libvirt(client, proxy):
    print("  [1/10] 更新 libvirt 和 libvirt-python3")
    if not run_cmd(client, "yum update -y libvirt", proxy):
        return False
    return run_cmd(client, "yum update -y libvirt-python3", proxy)

def step2_configure_libvirtd(client, proxy=None):
    print("  [2/10] 配置 libvirtd 服务 --listen")
    service_file = "/usr/lib/systemd/system/libvirtd.service"
    check_cmd = f"grep -q 'Environment=LIBVIRTD_ARGS=.*--listen' {service_file}"
    exit_code, _, _ = exec_cmd(client, check_cmd, use_login_shell=False)
    if exit_code == 0:
        print("    --listen 已存在，无需修改")
        return True
    add_cmd = f"sed -i 's/^Environment=LIBVIRTD_ARGS=.*/Environment=LIBVIRTD_ARGS=--listen/' {service_file}"
    exit_code, _, err = exec_cmd(client, add_cmd, use_login_shell=False)
    if exit_code != 0:
        print(f"    修改服务文件失败: {err}")
        return False
    print("    已添加 --listen")
    cmds = [
        "systemctl mask libvirtd.socket libvirtd-ro.socket libvirtd-admin.socket libvirtd-tcp.socket libvirtd-tls.socket",
        "systemctl daemon-reload",
        "systemctl restart libvirtd"
    ]
    for cmd in cmds:
        exit_code, _, err = exec_cmd(client, cmd, use_login_shell=False)
        if exit_code != 0:
            print(f"    命令失败: {cmd}\n    错误: {err}")
            return False
    return True

def step3_update_qemu(client, proxy):
    print("  [3/10] 更新 qemu*")
    return run_cmd(client, "yum update -y qemu*", proxy)

def step4_update_memlink(client, proxy):
    print("  [4/10] 更新 memlinkd")
    if not run_cmd(client, "yum update -y memlinkd", proxy):
        return False
    print("    重启 memlinkd")
    exec_cmd(client, "systemctl restart memlinkd", use_login_shell=False)
    return True

def step5_install_smap(client, proxy):
    print("  [5/10] 安装 SMAP")
    # 创建 ubturbo 用户和组
    exec_cmd(client, "groupadd -r ubturbo 2>/dev/null || true", use_login_shell=False)
    exec_cmd(client, "useradd -r -g ubturbo -s /sbin/nologin ubturbo 2>/dev/null || true", use_login_shell=False)
    # 配置 sudoers
    sudoers_file = "/etc/sudoers.d/ubturbo"
    exec_cmd(client, f"touch {sudoers_file}", use_login_shell=False)
    sudo_cmd = f"echo 'ubturbo ALL=(root) NOPASSWD:/usr/local/bin/cat.sh' > {sudoers_file}"
    exec_cmd(client, sudo_cmd, use_login_shell=False)
    # 关闭内核特性
    kernel_opts = [
        "echo 0 > /proc/sys/kernel/numa_balancing",
        "echo 0 > /proc/sys/vm/compaction_proactiveness",
        "echo never > /sys/kernel/mm/transparent_hugepage/defrag",
        "echo never > /sys/kernel/mm/transparent_hugepage/enabled"
    ]
    for opt in kernel_opts:
        exec_cmd(client, opt, use_login_shell=False)
    # 安装 SMAP rpm
    base_dir = f"/home/Packages/BeiMing"
    if not find_and_install_rpm(client, base_dir, "ubturbo-smap-*.aarch64.rpm"):
        print("    安装 SMAP rpm 失败")
        return False
    # 插入内核模块
    mod_dir = "/lib/modules/smap"
    exec_cmd(client, f"cd {mod_dir} && insmod smap_tracking_core.ko", use_login_shell=False)
    exec_cmd(client, f"cd {mod_dir} && insmod smap_histogram_tracking.ko", use_login_shell=False)
    exec_cmd(client, f"cd {mod_dir} && insmod smap_access_tracking.ko smap_scene=2 enable_hist=1", use_login_shell=False)
    exec_cmd(client, f"cd {mod_dir} && insmod smap_tiering.ko smap_scene=2", use_login_shell=False)
    return True

def step6_install_ubturbo(client, proxy):
    print("  [6/10] 安装 UBTurbo 框架")
    base_dir = f"/home/Packages/BeiMing"
    if not find_and_install_rpm(client, base_dir, "ubturbo-rmrs*.aarch64.rpm"):
        return False
    exec_cmd(client, "usermod -aG libvirt ubturbo", use_login_shell=False)
    exec_cmd(client, "groups ubturbo", use_login_shell=False)
    sudoers_file = "/etc/sudoers.d/ubturbo"
    exec_cmd(client, f"touch {sudoers_file}", use_login_shell=False)
    sudo_cmd = f"echo 'ubturbo ALL=(root) NOPASSWD:/usr/local/bin/cat.sh' > {sudoers_file}"
    exec_cmd(client, sudo_cmd, use_login_shell=False)
    exec_cmd(client, "usermod -aG ubturbo ubse 2>/dev/null || true", use_login_shell=False)
    exec_cmd(client, "systemctl restart ubturbo", use_login_shell=False)
    status_cmd = "systemctl status ubturbo --no-pager | grep -q 'active (running)'"
    exit_code, _, _ = exec_cmd(client, status_cmd, use_login_shell=False)
    if exit_code != 0:
        print("    警告: ubturbo 服务未正常运行")
        return False
    return True

def step7_install_mempooling(client, proxy):
    print("  [7/10] 安装 mempooling 插件")
    conf_file = "/opt/ubturbo/conf/ubturbo_plugin_admission.conf"
    exec_cmd(client, f"sed -i 's/^#rmrs=777/rmrs=777/' {conf_file}", use_login_shell=False)
    exec_cmd(client, "systemctl restart ubturbo", use_login_shell=False)
    check_cmd = "grep -q 'RMRS plugin initialization succeed.' /var/log/ubturbo/rmrs.log"
    exit_code, _, _ = exec_cmd(client, check_cmd, use_login_shell=False)
    if exit_code != 0:
        print("    警告: RMRS 插件未成功启动")
    base_dir = f"/home/Packages/BeiMing"
    if not find_and_install_rpm(client, base_dir, "ubs-engine-rmrs*.aarch64.rpm"):
        print("    安装 ubs-engine-rmrs 失败")
        return False
    ubse_conf = "/etc/ubse/ubse_plugin_admission.conf"
    exec_cmd(client, f"sed -i 's/^# virt_agent=205/virt_agent=205/' {ubse_conf}", use_login_shell=False)
    exec_cmd(client, f"sed -i 's/^# mempooling=777/mempooling=777/' {ubse_conf}", use_login_shell=False)
    return True

def step8_install_ub_dma(client, proxy):
    print("  [8/10] 安装 ub-dma")
    base_dir = f"/home/Packages/BeiMing"
    if not find_and_install_rpm(client, base_dir, "ubturbo-ubdma*.aarch64.rpm", "--force"):
        return False
    exec_cmd(client, "insmod /lib/modules/ub_dma/ub_dma.ko", use_login_shell=False)
    return True

def step9_install_virtagent(client, proxy):
    print("  [9/10] 安装 VirtAgent")
    base_dir = f"/home/Packages/BeiMing"
    if not find_and_install_rpm(client, base_dir, "ubs-engine-virtagent-*.aarch64.rpm"):
        return False
    exec_cmd(client, "systemctl restart ubse", use_login_shell=False)
    return True

def step10_install_openstack_plugin(client, proxy):
    print("  [10/10] 安装 OpenStack 插件")
    base_dir = f"/home/Packages/BeiMing"
    if not find_and_install_rpm(client, base_dir, "ubs-openstack-python3.11-*.aarch64.rpm"):
        return False
    exec_cmd(client, "usermod -aG ubse ubs-scheduler 2>/dev/null || true", use_login_shell=False)
    exec_cmd(client, "usermod -aG ubse nova 2>/dev/null || true", use_login_shell=False)
    return True

def main():
    if len(sys.argv) != 2:
        print("用法: python3 step_virtualization.py <config.yaml>")
        sys.exit(1)
    with open(sys.argv[1], 'r', encoding='utf-8') as f:
        config = yaml.safe_load(f)

    proxy = config.get("proxy")
    test_hosts = config.get("test_hosts", [])
    if not test_hosts:
        print("没有 test_hosts")
        sys.exit(0)

    all_ok = True
    for tester in test_hosts:
        ip = tester.get('ip')
        if not ip:
            print("警告: 测试机配置缺少 ip 字段，跳过")
            continue
        print(f"\n--- 测试机 {ip} 安装虚拟化组件 ---")
        client = ssh_connect(tester)
        if not client:
            all_ok = False
            continue

        steps = [
            (step1_update_libvirt, (client, proxy)),
            (step2_configure_libvirtd, (client, proxy)),
            (step3_update_qemu, (client, proxy)),
            (step4_update_memlink, (client, proxy)),
            (step5_install_smap, (client, proxy)),
            (step6_install_ubturbo, (client, proxy)),
            (step7_install_mempooling, (client, proxy)),
            (step8_install_ub_dma, (client, proxy)),
            (step9_install_virtagent, (client, proxy)),
            (step10_install_openstack_plugin, (client, proxy))
        ]

        for func, args in steps:
            if not func(*args):
                print(f"  ✗ {func.__name__} 失败")
                all_ok = False
                break
        client.close()

    sys.exit(0 if all_ok else 1)

if __name__ == "__main__":
    main()

