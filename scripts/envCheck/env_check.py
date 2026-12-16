#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""环境清理：从执行机获取清理脚本，传输到测试机并执行（安全加固版）"""

import sys
import re
import shlex
import yaml
from common import ssh_connect, exec_cmd
import os
import subprocess

def run_check_on_tester(tester, script_path):
    ip = tester["ip"]
    user = tester["user"]
    remote_script = "/tmp/check_script.sh"

    # 转义变量防止注入
    escaped_ip = shlex.quote(ip)
    escaped_user = shlex.quote(user)
    escaped_script = shlex.quote(script_path)
    escaped_remote_script = shlex.quote(remote_script)

    # 1. scp 传输脚本
    scp_cmd = ["scp", escaped_script, f"{escaped_user}@{escaped_ip}:{escaped_remote_script}"]
    result = subprocess.run(scp_cmd, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)

    if result.returncode != 0:
        print(f"  ✗ 传输检测脚本失败: {result.stderr.strip()}")
        return False

    # 2. 执行脚本，自动输入n，即只检测环境，不执行打流测试
    input_data = f"2\n"
    exec_remote_cmd = f"bash {escaped_remote_script}"
    client = ssh_connect(tester)
    exit_code, out, err = exec_cmd(client, exec_remote_cmd, use_login_shell=False, input_data=input_data)

    # 3. 删除远程脚本，并检查结果
    rm_cmd = f"rm -f {escaped_remote_script}"
    rm_exit, _, rm_err = exec_cmd(client, rm_cmd, use_login_shell=False)
    if rm_exit != 0:
        print(f"  ⚠ 删除远程脚本失败: {rm_err}")

    client.close()

    if exit_code in (0, 1):
        print(f"  ✓ 检测完成 (exit {exit_code})")
        if out:
            print(f"    输出: {out}")
        return True
    else:
        print(f"  ✗ 检测失败 (exit {exit_code})")
        if err: print(f"    错误: {err}")
        if out: print(f"    输出: {out}")
        return False

def main():
    if len(sys.argv) != 2:
        print("用法: python3 clean.py <config.yaml>")
        sys.exit(1)
    with open(sys.argv[1], 'r', encoding='utf-8') as f:
        config = yaml.safe_load(f)

    test_hosts = config.get("test_hosts", [])
    if not test_hosts:
        print("错误: 配置文件中缺少test_hosts")
        sys.exit(1)

    current_path = os.path.dirname(os.path.abspath(__file__))
    env_check_script = f"{current_path}/env_check.sh"
    all_ok = True
    for tester in test_hosts:
        print(f"\n--- 检测测试机 {tester['ip']} ---")
        if not run_check_on_tester(tester, env_check_script):
            all_ok = False
    sys.exit(0 if all_ok else 1)

if __name__ == "__main__":
    main()
