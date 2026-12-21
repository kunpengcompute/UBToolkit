#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""安装用户层驱动、URMA、obmm、sysSentry等，关闭防火墙（支持代理，安全转义）"""

import sys
import shlex
import yaml
from common import ssh_connect, exec_cmd, is_local_host, script_transfer
import os

def run_ubbase_on_tester(local_client, client, tester, src_ubbase_path):
    ip = tester["ip"]
    user = tester["user"]
    dest_path = "/tmp/ubbase.sh"

    # 转义所有变量，防止命令注入
    safe_ip = shlex.quote(ip)
    safe_user = shlex.quote(user)
    safe_src_ubbase_path = shlex.quote(src_ubbase_path)
    safe_dest_path = shlex.quote(dest_path)

    # 传输脚本
    cp_config = {"src_path": safe_src_ubbase_path, "dest_path": safe_dest_path, "user": safe_user, "ip": safe_ip}
    if not script_transfer(local_client, tester, cp_config=cp_config):
        return False

    exec_remote_cmd = f'chmod +x {safe_dest_path} && sh {safe_dest_path}'
    exit_code, _, err = exec_cmd(client, exec_remote_cmd, use_login_shell=False)
    if exit_code != 0:
        print(f"  执行 ubbase.sh 失败: {err}")
        return False

    # 清理远程脚本
    rm_cmd = f'rm -f {safe_dest_path}'
    exec_cmd(client, rm_cmd, use_login_shell=False)
    return True

def install_version_packages(client, components_verison, proxy=None):
    """安装软件包，返回 True 表示所有安装命令成功，否则 False"""
    prefix = ""
    if proxy:
        safe_proxy = shlex.quote(proxy)
        prefix = f"export http_proxy={safe_proxy} && export https_proxy={safe_proxy} && "
    cmds = [
        f"{prefix}yum install -y libummu*-{components_verison['libummu']} || echo '部分包缺失'",
        f"{prefix}yum install -y libcdma*-{components_verison['libcdma']} || echo '部分包缺失'",
        f"{prefix}yum install -y ubctl*-{components_verison['ubctl']} || echo '部分包缺失'",
        f"{prefix}yum install -y ubutils*-{components_verison['ubutils']} || echo '部分包缺失'",
        f"{prefix}yum install -y umdk-urma-*-{components_verison['umdk']} || echo '部分包缺失'",
        f"{prefix}yum install -y obmm*-{components_verison['obmm']} || echo '部分包缺失'",
        f"{prefix}yum install -y ubfm-*-conf || echo '部分包缺失'",
        f"{prefix}yum install -y ubfm-*-dkms || echo '部分包缺失'",
        f"{prefix}yum install -y \
            sysSentry-{components_verison['sysSentry']} \
            libxalarm-{components_verison['sysSentry']} \
            sentry_msg_monitor-{components_verison['sysSentry']} || echo '部分包缺失'",
        "systemctl stop firewalld",
        "systemctl disable firewalld"
    ]
    success = True
    for cmd in cmds:
        exit_code, _, err = exec_cmd(client, cmd, use_login_shell=False)
        if exit_code != 0:
            print(f"  命令执行失败: {cmd}\n  错误: {err}")
            success = False
    return success

def main():
    if len(sys.argv) != 2:
        print("用法: python3 step_drivers_libs.py <config.yaml>")
        sys.exit(1)
    with open(sys.argv[1], 'r', encoding='utf-8') as f:
        config = yaml.safe_load(f)

    test_hosts = config.get("test_hosts", [])
    proxy = config.get("proxy")  # 可选

    if not test_hosts:
        print("缺少 executor 或 test_hosts")
        sys.exit(1)

    current_path = os.path.dirname(os.path.abspath(__file__))
    src_ubbase_path = f"{current_path}/ubbase.sh"

    local_ssh_client = None
    for tester in test_hosts:
        if is_local_host(tester):
            local_ssh_client = ssh_connect(tester)
            break

    all_ok = True
    for tester in test_hosts:
        print(f"\n--- 测试机 {tester['ip']} 驱动安装 ---")
        client = ssh_connect(tester)
        if not client:
            all_ok = False
            continue
        if not run_ubbase_on_tester(local_ssh_client, client, tester, src_ubbase_path):
            all_ok = False
            continue
        components_verison = {}
        deploy_cfg = config.get("deploy", {})
        components_verison["umdk"] = deploy_cfg.get("umdk_version", "25.12.0-B129.oe2403sp3")
        components_verison["obmm"] = deploy_cfg.get("obmm_version", "1.0-3.oe2403sp3")
        components_verison["libummu"] = deploy_cfg.get("libummu_version", "1.0.3-3.oe2403sp3")
        components_verison["libcdma"] = deploy_cfg.get("libcdma_version", "1.0.4-4.oe2403sp3")
        components_verison["ubutils"] = deploy_cfg.get("ubutils_version", "1.0.2-6.oe2403sp3")
        components_verison["ubctl"] = deploy_cfg.get("ubctl_version", "1.0.3-4.oe2403sp3")
        components_verison["sysSentry"] = deploy_cfg.get("sysSentry_version", "1.0.3-49.oe2403sp3")
        if not install_version_packages(client, components_verison, proxy=proxy):
            all_ok = False
        if client:
            client.close()

    if local_ssh_client:
        local_ssh_client.close()

    sys.exit(0 if all_ok else 1)

if __name__ == "__main__":
    main()
