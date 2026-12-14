#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""安装前环境准备，包括软件包准备、配置 yum 镜像源（根据 config.yaml 中的 mirror_repo 内容，支持代理）"""

import sys
import shlex   # 新增导入
import yaml
from common import ssh_connect, exec_cmd, is_local_host, script_transfer
import subprocess
import glob
import os

def setup_mirror(client, repo_content, proxy=None):
    repo_file = "/etc/yum.repos.d/custom.repo"
    cmds = [
        "mkdir -p /etc/yum.repos.d/backup",
        "mv /etc/yum.repos.d/*.repo /etc/yum.repos.d/backup/ 2>/dev/null || true",
        f"cat > {repo_file} << 'EOF'\n{repo_content}\nEOF",
        "echo 'sslverify=0' >> /etc/yum.conf"
    ]
    for cmd in cmds:
        exit_code, _, err = exec_cmd(client, cmd, use_login_shell=False)
        if exit_code != 0:
            print(f"  命令失败: {cmd}\n  错误: {err}")
            return False

    # 修改点 1: 对 proxy 进行转义，防止命令注入
    if proxy:
        safe_proxy = shlex.quote(proxy)
        yum_cmd = f"export http_proxy={safe_proxy} && export https_proxy={safe_proxy} && "
    else:
        yum_cmd = ""
    yum_cmd += "yum clean all && yum makecache"

    exit_code, out, err = exec_cmd(client, yum_cmd, use_login_shell=False)
    if exit_code != 0:
        print(f"  yum 更新失败: {err}")
        return False
    print("  镜像源配置成功")
    return True

def check_packages_exist(package_dir, components_patterns):
    res = True
    for component in components_patterns:
        for pattern in component:
            result = glob.glob(f"{package_dir}/{pattern}")
            if not result:
                print(f"  ✗ {pattern}软件包不存在")
                res = False
    return res

def transfer_packages(ssh_client_local, client, tester, software_dir):
    exec_cmd(client, f"mkdir -p {software_dir}", use_login_shell=False)
    ip = tester["ip"]
    user = tester["user"]

    # 转义所有变量，防止命令注入
    safe_ip = shlex.quote(ip)
    safe_user = shlex.quote(user)
    safe_src_dir = shlex.quote(software_dir)
    safe_dest_dir = os.path.dirname(safe_src_dir)

    # 传输脚本
    scp_config = {"src_path": safe_src_dir, "dest_path": safe_dest_dir,
                 "user": safe_user, "ip": safe_ip}
    return script_transfer(ssh_client_local, tester, cp_config=scp_config)

def main():
    if len(sys.argv) != 2:
        print("用法: python3 step_mirror_setup.py <config.yaml>")
        sys.exit(1)
    with open(sys.argv[1], 'r', encoding='utf-8') as f:
        config = yaml.safe_load(f)

    repo_content = config.get("mirror_repo")
    if not repo_content:
        print("错误: 配置文件中缺少 mirror_repo")
        sys.exit(1)

    proxy = config.get("proxy")  # 可选，可能为 None
    deploy_cfg = config.get("deploy", {})
    software_dir = config.get("package_dir", "/home/Packages/")
    patterns_cfg = deploy_cfg.get("patterns", {})
    ube_patterns = patterns_cfg.get("UBE", ["UBEngine-mami-*.rpm"])
    ubm_patterns = patterns_cfg.get("UBM", ["UBM-*.aarch64.rpm"])
    hcom_patterns = patterns_cfg.get("hcom", ["ubs-comm-lib-*.aarch64.rpm"])
    ubse_patterns = patterns_cfg.get("ubse", ["ubs-engine-*.aarch64.rpm"])
    ubsm_patterns = patterns_cfg.get("ubsm", ["ubs-mem-*.rpm"])
    if not check_packages_exist(software_dir,
                                [ube_patterns, ubm_patterns, hcom_patterns, ubse_patterns, ubsm_patterns]):
        print("提醒：软件包不全")
    else:
        print("软件包检查齐全")

    test_hosts = config.get("test_hosts", [])
    if not test_hosts:
        print("没有 test_hosts")
        sys.exit(0)
    ssh_client_local = None
    for tester in test_hosts:
        if is_local_host(tester):
            ssh_client_local = ssh_connect(tester)
            break

    all_ok = True
    for tester in test_hosts:
        # 修改点 2: 检查 ip 字段是否存在，若不存在则跳过并警告
        if 'ip' not in tester:
            print("警告: 测试机配置缺少 'ip' 字段，跳过该条目")
            all_ok = False
            continue
        print(f"--- 配置测试机 {tester['ip']} 镜像源 ---")
        client = ssh_connect(tester)
        if not client:
            all_ok = False
            continue
        if not is_local_host(tester):
            if not transfer_packages(ssh_client_local, client, tester, software_dir):
                print("错误：传输软件包到其他节点失败")
        if not setup_mirror(client, repo_content, proxy):
            all_ok = False
        client.close()
    if ssh_client_local:
        ssh_client_local.close()
    sys.exit(0 if all_ok else 1)

if __name__ == "__main__":
    main()
