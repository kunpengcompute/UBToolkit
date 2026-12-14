#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""环境清理：从执行机获取清理脚本，传输到测试机并执行（安全加固版）"""

import sys
import re
import shlex
import yaml
from common import ssh_connect, exec_cmd, is_local_host, script_transfer
import os

def validate_components(components: str) -> bool:
    """
    校验 components 仅包含数字、逗号、连字符和空格（允许范围如 '1-14' 或 '1,3,5'）。
    返回 True 表示合法，否则 False。
    """
    # 允许：数字、逗号、连字符、空格（可选）以及可能的组合
    if re.fullmatch(r'[\d,\-\s]+', components):
        return True
    return False

def run_clean_on_tester(ssh_client, tester, script_path, components):
    ip = tester["ip"]
    user = tester["user"]
    remote_script = "/tmp/clean_script.sh"

    # 校验 components 合法性
    if not validate_components(components):
        print(f"  ✗ 无效的清理组件编号: {components} (仅允许数字、逗号、连字符)")
        return False

    # 转义变量防止注入
    escaped_ip = shlex.quote(ip)
    escaped_user = shlex.quote(user)
    escaped_script = shlex.quote(script_path)
    escaped_remote_script = shlex.quote(remote_script)

    # 1. scp 传输脚本
    cp_config = {"src_path": escaped_script, "dest_path": escaped_remote_script, "user": escaped_user, "ip": escaped_ip}
    if not script_transfer(ssh_client, tester, cp_config=cp_config):
        return False

    # 2. 执行脚本，自动输入组件编号 + y
    input_data = f"{components}\ny\n"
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
        print(f"  ✓ 清理完成 (exit {exit_code})")
        if out:
            print(f"    输出: {out}")
        return True
    else:
        print(f"  ✗ 清理失败 (exit {exit_code})")
        if err: print(f"    错误: {err}")
        if out: print(f"    输出: {out}")
        return False

def main():
    if len(sys.argv) != 2:
        print("用法: python3 clean.py <config.yaml>")
        sys.exit(1)
    with open(sys.argv[1], 'r', encoding='utf-8') as f:
        config = yaml.safe_load(f)

    clean_cfg = config.get("clean", {})
    if not clean_cfg.get("enabled", False):
        print("清理步骤已禁用 (clean.enabled = false)")
        sys.exit(0)

    components = clean_cfg.get("components", "1-14")
    test_hosts = config.get("test_hosts", [])
    if not test_hosts:
        print("错误: 配置文件中缺少test_hosts")
        sys.exit(1)
    ssh_client = None
    for tester in test_hosts:
        if is_local_host(tester):
            ssh_client = ssh_connect(tester)
            break

    current_path = os.path.dirname(os.path.abspath(__file__))
    env_clean_script = f"{current_path}/env_clean.sh"
    all_ok = True
    for tester in test_hosts:
        print(f"\n--- 清理测试机 {tester['ip']} ---")
        if not run_clean_on_tester(ssh_client, tester, env_clean_script, components):
            all_ok = False
    ssh_client.close()
    sys.exit(0 if all_ok else 1)

if __name__ == "__main__":
    main()
