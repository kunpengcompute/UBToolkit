#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""安装 UBE 和 UBM 模块"""

import sys
import shlex
import yaml
from common import ssh_connect, exec_cmd

def install_rpm(client, directory, pattern, extra_opts=""):
    """
    安装匹配 pattern 的第一个 rpm 包。
    directory 会被转义以保证命令安全，pattern 保持原样以支持通配符。
    """
    safe_dir = shlex.quote(directory)
    # pattern 不转义，保证通配符 * 能正常展开
    find_cmd = f"cd {safe_dir} && ls {pattern} 2>/dev/null | head -1"
    exit_code, rpm_file, _ = exec_cmd(client, find_cmd, use_login_shell=False)
    if exit_code != 0 or not rpm_file:
        print(f"  未找到匹配: {pattern} in {directory}")
        return False
    # 对找到的具体文件名转义
    safe_rpm = shlex.quote(rpm_file)
    install_cmd = f"cd {safe_dir} && rpm -ivh {safe_rpm} {extra_opts}"
    exit_code, _, err = exec_cmd(client, install_cmd, use_login_shell=False)
    if exit_code != 0:
        print(f"  安装失败 {rpm_file}: {err}")
        return False
    print(f"  安装成功: {rpm_file}")
    return True

def main():
    if len(sys.argv) != 2:
        print("用法: python3 step_ube_ubm.py <config.yaml>")
        sys.exit(1)
    with open(sys.argv[1], 'r', encoding='utf-8') as f:
        config = yaml.safe_load(f)

    software_dir = config.get("package_dir", "/home/Packages/")

    deploy_cfg = config.get("deploy", {})
    patterns_cfg = deploy_cfg.get("patterns", {})
    ube_patterns = patterns_cfg.get("UBE", ["UBEngine-mami-*.rpm"])
    ubm_patterns = patterns_cfg.get("UBM", ["UBM-*.aarch64.rpm"])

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
        print(f"--- 测试机 {ip} 安装 UBE/UBM ---")
        client = ssh_connect(tester)
        if not client:
            all_ok = False
            continue

        # 安装 UBE
        for ube_pattern in ube_patterns:
            if not install_rpm(client, software_dir, ube_pattern):
                all_ok = False
        modprobe_cmd = f"modprobe mami_ubfabric && modprobe mami_fmdevm && modprobe mami_mctrlq && modprobe mami_linkcom && modprobe drv_auth && modprobe xshmem"
        print(f"  执行命令: {modprobe_cmd}")
        exec_cmd(client, modprobe_cmd, use_login_shell=False)
        exec_cmd(client, "systemctl restart mami",  use_login_shell=False)
        # 安装 UBM：优先使用专用目录，失败则尝试 UBE 目录
        for ubm_pattern in ubm_patterns:
            if not install_rpm(client, software_dir, ubm_pattern, "--nodeps --replacefiles"):
                all_ok = False
        client.close()

    sys.exit(0 if all_ok else 1)

if __name__ == "__main__":
    main()
