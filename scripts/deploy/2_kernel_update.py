#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""更新内核、配置启动参数、设置默认启动项，自动配置物理机 Slot ID（通过 BMC），并自动等待重启恢复（支持代理）"""

import sys
import time
import socket
import subprocess
import re
import shlex
import yaml
import paramiko
from common import ssh_connect, exec_cmd
import os

# --------------------------- BMC 操作函数 ---------------------------
def get_current_slot_id(client):
    """通过 dmidecode -t 131 获取当前物理机的 Slot ID，失败返回 None"""
    cmd = "dmidecode -t 131 2>/dev/null"
    exit_code, out, _ = exec_cmd(client, cmd, use_login_shell=False)
    if exit_code != 0 or not out:
        return None
    lines = out.splitlines()
    for i, line in enumerate(lines):
        if "Header and Data:" in line and i + 1 < len(lines):
            hex_line = lines[i + 1].strip()
            hex_bytes = re.findall(r'[0-9a-fA-F]{2}', hex_line)
            if len(hex_bytes) >= 8:
                try:
                    return int(hex_bytes[7], 16)
                except ValueError:
                    pass
    return None

def set_slot_id_via_bmc(bmc_info, expected_slot_id):
    if not bmc_info or 'ip' not in bmc_info or 'user' not in bmc_info or 'password' not in bmc_info:
        print("  ✗ BMC 信息不完整，缺少 ip/user/password")
        return False

    print(f"  连接 BMC {bmc_info['ip']} ...")
    try:
        bmc_client = paramiko.SSHClient()
        bmc_client.set_missing_host_key_policy(paramiko.AutoAddPolicy())
        bmc_client.connect(
            hostname=bmc_info['ip'],
            port=bmc_info.get('port', 22),
            username=bmc_info['user'],
            password=bmc_info['password'],
            timeout=10
        )
        mdbctl_cmd = "/opt/bmc/skynet/lua /opt/bmc/apps/mdbctl/service/mdbctl.lua"
        cmd_set = f"bash -l -c '{mdbctl_cmd} setprop set SuperPodLabel_1_01010A bmc.kepler.Chassis.SuperPodLabel LogicalSlotNumber {expected_slot_id}'"
        stdin, stdout, stderr = bmc_client.exec_command(cmd_set, get_pty=True)
        set_out = stdout.read().decode().strip()
        set_err = stderr.read().decode().strip()
        print(f"  标准输出: {set_out if set_out else '(空)'}")
        print(f"  标准错误: {set_err if set_err else '(空)'}")
        if "Success" not in set_out:
            print(f"  ✗ 设置失败，输出中未包含 'Success'")
            bmc_client.close()
            return False
        print(f"  ✓ 设置命令成功")
        cmd_commit = f"bash -l -c '{mdbctl_cmd} commit all'"
        stdin, stdout, stderr = bmc_client.exec_command(cmd_commit, get_pty=True)
        commit_out = stdout.read().decode().strip()
        if commit_out:
            print(f"  提交输出: {commit_out}")
        cmd_get = f"bash -l -c '{mdbctl_cmd} getprop SuperPodLabel_1_01010A bmc.kepler.Chassis.SuperPodLabel LogicalSlotNumber'"
        stdin, stdout, stderr = bmc_client.exec_command(cmd_get, get_pty=True)
        get_out = stdout.read().decode().strip()
        print(f"  验证输出: {get_out if get_out else '(空)'}")
        if str(expected_slot_id) in get_out:
            print(f"  ✓ 验证成功，当前 Slot ID = {expected_slot_id}")
        else:
            print(f"  ⚠ 验证失败，返回值: {get_out}")
        bmc_client.close()
        return True
    except Exception as e:
        print(f"  ✗ BMC 操作异常: {e}")
        return False

def ensure_slot_id(tester, expected_id):
    ip = tester['ip']
    print(f"  检查 {ip} 的 Slot ID ...")
    client = ssh_connect(tester)
    if not client:
        print(f"  无法连接 {ip} 检查 Slot ID，跳过")
        return False
    current = get_current_slot_id(client)
    client.close()
    if current is None:
        print(f"  无法获取 {ip} 的 Slot ID，跳过设置")
        return False
    print(f"  当前 Slot ID: {current}")
    if current == expected_id:
        print(f"  Slot ID 已正确配置为 {expected_id}")
        return True
    else:
        print(f"  Slot ID 不正确 (当前={current}, 期望={expected_id})，需要通过 BMC 设置")
        bmc_info = tester.get('bmc')
        if not bmc_info:
            print(f"  错误: {ip} 未配置 bmc 信息，无法设置")
            return False
        return set_slot_id_via_bmc(bmc_info, expected_id)

def install_rpm_list(client, directory, patterns):
    """
    安装目录下匹配任意 pattern 的所有 rpm 包。
    directory 转义，pattern 保持原样以支持通配符。
    """
    if not directory:
        return False
    safe_dir = shlex.quote(directory)
    success = True
    for pattern in patterns:
        # pattern 不转义，保留通配符
        find_cmd = f"cd {safe_dir} && ls {pattern} 2>/dev/null"
        exit_code, files, _ = exec_cmd(client, find_cmd, use_login_shell=False)
        if exit_code != 0 or not files:
            print(f"  未找到匹配: {pattern}")
            continue
        for rpm_file in files.splitlines():
            safe_rpm = shlex.quote(rpm_file)
            install_cmd = f"cd {safe_dir} && rpm -ivh {safe_rpm}"
            exit_code, _, err = exec_cmd(client, install_cmd, use_login_shell=False)
            if exit_code != 0:
                print(f"  安装失败 {rpm_file}: {err}")
                success = False
            else:
                print(f"  安装成功: {rpm_file}")
    return success

def update_kernel_version(client, host, kernel_ver, boot_params, proxy=None):
    import re

    # 提取内核核心版本数字部分（用于匹配菜单项）
    match = re.search(r'(\d+\.\d+\.\d+-\d+\.\d+\.\d+\.\d+)', kernel_ver)
    if match:
        kernel_core = match.group(1)
    else:
        kernel_core = kernel_ver.split('-')[1] if '-' in kernel_ver else kernel_ver
        kernel_core = re.sub(r'\.oe\d+sp\d+.*$', '', kernel_core)

    # 检查当前运行的内核版本
    exit_code, current, _ = exec_cmd(client, "uname -r", use_login_shell=False)
    current = current.strip()
    target = kernel_ver.split('-', 1)[1] if '-' in kernel_ver else kernel_ver
    need_reboot = False

    if target in current:
        print(f"  当前内核 {current} 已是目标版本，跳过内核更新")
    else:
        print(f"  安装/更新内核: {kernel_ver}")
        safe_proxy = shlex.quote(proxy) if proxy else None
        prefix = f"export http_proxy={safe_proxy} && export https_proxy={safe_proxy} && " if safe_proxy else ""

        # 安装内核（yum install 幂等，已安装不会失败）
        yum_cmd = f"{prefix}yum install -y {kernel_ver}"
        exit_code, _, err = exec_cmd(client, yum_cmd, use_login_shell=False)
        if exit_code != 0:
            print(f"  内核安装失败: {err}")
            return None
        need_reboot = True   # 无论是否已安装，只要当前不是目标内核，就需要重启

        # 安装内核开发包
        dev_cmd = f"{prefix}yum install -y kernel-devel kernel-headers kernel-tools"
        exit_code, _, err = exec_cmd(client, dev_cmd, use_login_shell=False)
        if exit_code != 0:
            print(f"  安装内核开发包失败: {err}")
            return None

        # ---------- 获取所有内核 menuentry 并找到目标内核的索引 ----------
        grub_cfg_paths = ["/boot/efi/EFI/openEuler/grub.cfg", "/etc/grub2-efi.cfg"]
        grub_cfg = None
        for path in grub_cfg_paths:
            if exec_cmd(client, f"test -f {path}", use_login_shell=False)[0] == 0:
                grub_cfg = path
                break
        if not grub_cfg:
            print("  未找到 grub 配置文件，无法设置默认启动项")
        else:
            # 提取 menuentry 行中的内核版本（使用 sed 精确提取，过滤 rescue）
            cmd = f"grep '^menuentry' {grub_cfg} | sed -n \"s/.*'openEuler (\\([^)]*\\)).*/\\1/p\" | grep -v '^0-rescue'"
            exit_code, kernel_versions, _ = exec_cmd(client, cmd, use_login_shell=False)
            if not kernel_versions:
                print("  无法解析内核列表，跳过默认启动项设置")
            else:
                versions = kernel_versions.splitlines()
                print(f"  解析到的内核版本列表: {versions}")  # 调试输出
                target_index = -1
                for idx, ver in enumerate(versions):
                    if kernel_core in ver:
                        target_index = idx
                        break
                if target_index == -1:
                    print(f"  未在菜单中找到匹配内核 {kernel_core}，跳过设置默认启动项")
                else:
                    print(f"  目标内核索引: {target_index}")
                    set_default_cmd = f"grub2-set-default {target_index}"
                    exec_cmd(client, set_default_cmd, use_login_shell=False)
                    print(f"  已设置默认启动项索引为 {target_index}")
                    check_cmd = "grub2-editenv list | grep 'saved_entry='"
                    exit_code, out, _ = exec_cmd(client, check_cmd, use_login_shell=False)
                    if out and str(target_index) in out:
                        print(f"  验证成功，默认启动项已设置为 {target_index}")
                    else:
                        print(f"  警告: 默认启动项验证失败，当前输出: {out}")

    # 安装依赖库（幂等）
    safe_proxy = shlex.quote(proxy) if proxy else None
    for lib in ["libboundscheck", "cpp-httplib"]:
        prefix = f"export http_proxy={safe_proxy} && export https_proxy={safe_proxy} && " if safe_proxy else ""
        cmd = f"{prefix}yum install -y {lib}"
        exec_cmd(client, cmd, use_login_shell=False)

    # ---------- 配置内核启动参数：通过 /etc/default/grub 和 grub2-mkconfig ----------
    grub_default = "/etc/default/grub"
    # 1. 先备份
    exec_cmd(client, f"cp {grub_default} {grub_default}.bak", use_login_shell=False)

    # 2. 获取当前 GRUB_CMDLINE_LINUX 的值
    get_cmd = f"grep -E '^GRUB_CMDLINE_LINUX=' {grub_default} | sed 's/GRUB_CMDLINE_LINUX=\"\\(.*\\)\"/\\1/'"
    exit_code, current_line, _ = exec_cmd(client, get_cmd, use_login_shell=False)
    if not current_line:
        current_line = ""
    print(f"  当前 GRUB_CMDLINE_LINUX: {current_line}")

    # 3. 需要追加的参数（来自 boot_params）
    # 检查是否缺失参数
    missing_any = False
    for p in boot_params.split():
        key = p.split('=')[0] if '=' in p else p
        if key not in current_line:
            missing_any = True
            break

    params_modified = False   # 新增标志，记录参数是否被修改

    if not missing_any:
        print("  所有内核参数已存在，无需修改")
    else:
        # 构造要追加的字符串
        append_str = ' ' + boot_params + ' '
        # 使用 sed 在 GRUB_CMDLINE_LINUX=" 后面插入参数
        sed_cmd = f"sed -i 's/^GRUB_CMDLINE_LINUX=\"/&{append_str}/' {grub_default}"
        exit_code, _, err = exec_cmd(client, sed_cmd, use_login_shell=False)
        if exit_code != 0:
            print(f"  修改 /etc/default/grub 失败: {err}")
        else:
            print(f"  已添加参数: {boot_params}")
            params_modified = True   # 参数被修改

            # 4. 重新生成 grub 配置（UEFI 路径）
            grub_cfg = "/boot/efi/EFI/openEuler/grub.cfg"
            if exec_cmd(client, f"test -f {grub_cfg}", use_login_shell=False)[0] != 0:
                grub_cfg = "/boot/grub2/grub.cfg"
            mkconfig_cmd = f"grub2-mkconfig -o {grub_cfg}"
            exit_code, _, err = exec_cmd(client, mkconfig_cmd, use_login_shell=False)
            if exit_code == 0:
                print(f"  已重新生成 grub 配置: {grub_cfg}")
            else:
                print(f"  grub2-mkconfig 失败: {err}，尝试 grub-mkconfig")
                alt_cmd = f"grub-mkconfig -o {grub_cfg}"
                exit_code, _, err = exec_cmd(client, alt_cmd, use_login_shell=False)
                if exit_code == 0:
                    print(f"  已重新生成 grub 配置: {grub_cfg}")
                else:
                    print("  所有生成方式均失败，请手动运行 grub2-mkconfig")

    # 判断是否需要重启（当前内核已是目标版本且参数被修改）
    if target in current and params_modified:
        need_reboot = True
        print("  内核参数已更新，需要重启生效")

    return need_reboot

def send_reboot(client):
    try:
        transport = client.get_transport()
        channel = transport.open_session()
        channel.exec_command("nohup reboot -f > /dev/null 2>&1 &")
        time.sleep(2)
        channel.close()
    except Exception as e:
        print(f"  发送重启命令异常: {e}")

# --------------------------- 主流程（修改点） ---------------------------
def main():
    if len(sys.argv) != 2:
        print("用法: python3 step_kernel_update.py <config.yaml>")
        sys.exit(1)
    with open(sys.argv[1], 'r', encoding='utf-8') as f:
        config = yaml.safe_load(f)

    deploy_cfg = config.get("deploy", {})
    kernel_ver = deploy_cfg.get("kernel_version")
    boot_params = deploy_cfg.get("boot_params")
    proxy = config.get("proxy")
    if not kernel_ver:
        print("错误: 未配置 deploy.kernel_version")
        sys.exit(1)

    test_hosts = config.get("test_hosts", [])
    if not test_hosts:
        print("没有 test_hosts")
        sys.exit(0)

    # 第一步：检查每个测试机配置中是否包含 slot_id
    print("\n===== 检查测试机 Slot ID 配置 =====")
    slot_ok = True
    for tester in test_hosts:
        ip = tester.get('ip')
        slot_id = tester.get('slot_id')
        if slot_id is None:
            print(f"错误: 测试机 {ip} 未配置 slot_id，请在 config.yaml 中为每个 test_hosts 添加 slot_id 字段")
            slot_ok = False
    if not slot_ok:
        sys.exit(1)

    # 第二步：配置 Slot ID（使用配置文件中指定的 slot_id）
    print("\n===== 配置物理机 Slot ID =====")
    for tester in test_hosts:
        ip = tester['ip']
        expected_id = tester['slot_id']
        print(f"\n--- 测试机 {ip} (预期 Slot ID = {expected_id}) ---")
        if not ensure_slot_id(tester, expected_id):
            print(f"  ⚠ {ip} Slot ID 配置失败，后续内核更新将被跳过")
            slot_ok = False
    if not slot_ok:
        print("部分测试机 Slot ID 配置失败，请检查 BMC 信息后重试")
        sys.exit(1)

    # 第三步：内核更新
    need_reboot_hosts = []
    for tester in test_hosts:
        ip = tester["ip"]
        print(f"\n--- 测试机 {ip} 内核更新 ---")
        client = ssh_connect(tester)
        if not client:
            continue

        result = update_kernel_version(client, ip, kernel_ver, boot_params, proxy)
        client.close()
        if result is None:
            print(f"  {ip} 内核更新失败，跳过")
        elif result is True:
            need_reboot_hosts.append(ip)

    if not need_reboot_hosts:
        print("\n没有需要重启的测试机，所有已完成。")
        sys.exit(0)

    # # 第四步：发送重启命令
    print("\n===== 发送重启命令 =====")
    need_reboot_local=False  # 执行该脚本的机器最后重启
    for ip in need_reboot_hosts:
        tester = next(t for t in test_hosts if t["ip"] == ip)
        client = ssh_connect(tester)
        if client:
            cmd = "hostname -I | awk '{print $1}'"
            result = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True, shell=True)
            if result.stdout.strip() == ip:
                need_reboot_local = True
                continue
            print(f"  向 {ip} 发送重启命令")
            send_reboot(client)
            client.close()
        else:
            print(f"  无法连接 {ip} 发送重启命令，请手动重启")
    if need_reboot_local:
        print("  向 本机 发送重启命令")
        os.system("reboot")


if __name__ == "__main__":
    main()