#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""安装 UBS Engine、UBS Comm、UBS Memery，配置并启动服务（支持通配符）"""

import sys
import shlex
import yaml
from common import ssh_connect, exec_cmd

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

def main():
    if len(sys.argv) != 2:
        print("用法: python3 step_ubse_ubsm.py <config.yaml>")
        sys.exit(1)
    with open(sys.argv[1], 'r', encoding='utf-8') as f:
        config = yaml.safe_load(f)

    software_dir = config.get("package_dir", "/home/Packages")

    # 读取 patterns，若无则使用默认（未转义，含通配符）
    deploy_cfg = config.get("deploy", {})
    patterns_cfg = deploy_cfg.get("patterns", {})
    hcom_patterns = patterns_cfg.get("hcom", ["ubs-comm-lib-*.aarch64.rpm", "ubs-comm-devel-*.aarch64.rpm"])
    ubse_patterns = patterns_cfg.get("ubse", [
        "python3-ubs-engine-*.noarch.rpm",
        "ubs-engine-*.aarch64.rpm",
        "ubs-engine-client-libs-*.aarch64.rpm",
        "ubs-engine-client-devel-*.aarch64.rpm"
    ])
    ubsm_pattern = patterns_cfg.get("ubsm", ["ubs-mem-*.rpm"])   # 原始 pattern，未转义
    test_hosts = config.get("test_hosts", [])
    if not test_hosts:
        print("没有 test_hosts")
        sys.exit(0)

    proxy = config.get("proxy")
    safe_proxy = shlex.quote(proxy) if proxy else None

    all_ips = []
    for tester in test_hosts:
        ip = tester.get('ip')
        all_ips.append(ip)

    all_ok = True
    for tester in test_hosts:
        ip = tester.get('ip')
        if not ip:
            print("警告: 测试机配置缺少 ip 字段，跳过")
            continue
        print(f"--- 测试机 {ip} 安装 UBSE/UBSM ---")
        client = ssh_connect(tester)
        if not client:
            all_ok = False
            continue
        
        prefix = f"export http_proxy={safe_proxy} && export https_proxy={safe_proxy} && " if safe_proxy else ""
        exit_code, _, err = exec_cmd(client, f"{prefix}yum install -y tar", use_login_shell=False)
        if exit_code != 0:
            print(f"  安装失败 tar: {err}")

        # HCOM
        if not install_rpm_list(client, software_dir, hcom_patterns):
            all_ok = False

        # UBSE
        if not install_rpm_list(client, software_dir, ubse_patterns):
            all_ok = False

        # 配置 ubse
        exec_cmd(client, "sed -i 's/cert.use=.*/cert.use=false/' /etc/ubse/ubse.conf 2>/dev/null || true", use_login_shell=False)
        all_ip_str = ','.join(all_ips)
        sed_cmd = f"sed -i 's/^# cluster.ipList=192.168.100.100-192.168.100.103/cluster.ipList={all_ip_str}/' /etc/ubse/ubse.conf"
        exec_cmd(client, sed_cmd, use_login_shell=False)
        exec_cmd(client, "systemctl restart ubse", use_login_shell=False)

        # UBSM 安装
        if not install_rpm_list(client, software_dir, ubsm_pattern):
            all_ok = False

        # 启动 UBSM
        exec_cmd(client, "systemctl restart ubsmd", use_login_shell=False)
        exec_cmd(client, "systemctl status ubsmd --no-pager", use_login_shell=False)
        client.close()

    sys.exit(0 if all_ok else 1)

if __name__ == "__main__":
    main()
