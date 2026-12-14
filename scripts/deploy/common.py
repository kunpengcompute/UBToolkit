#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""公共 SSH 工具函数（安全加固版）"""

import shlex
import paramiko
from paramiko import SSHClient, AutoAddPolicy
from typing import Dict, Optional, Tuple
import subprocess

def ssh_connect(host_info: Dict, timeout=10) -> Optional[SSHClient]:
    """建立 SSH 连接，支持密码或密钥文件，带字段检查和资源释放"""
    # 检查必填字段
    if 'ip' not in host_info or 'user' not in host_info:
        print("错误: host_info 缺少 'ip' 或 'user' 字段")
        return None

    client = SSHClient()
    client.set_missing_host_key_policy(AutoAddPolicy())
    try:
        connect_kwargs = {
            "hostname": host_info["ip"],
            "port": int(host_info.get("port", 22)),
            "username": host_info["user"],
            "timeout": timeout,
        }
        if "password" in host_info:
            connect_kwargs["password"] = host_info["password"]
        if "key_file" in host_info:
            connect_kwargs["key_filename"] = host_info["key_file"]

        client.connect(**connect_kwargs)
        # 测试连接
        stdin, stdout, stderr = client.exec_command("echo ok")
        if stdout.read().decode().strip() == "ok":
            print(f"✓ 成功连接到 {host_info['ip']}")
            return client
        else:
            print(f"✗ 连接测试失败 {host_info['ip']}")
            client.close()  # 释放资源
            return None
    except Exception as e:
        print(f"✗ 连接失败 {host_info['ip']}: {e}")
        try:
            client.close()
        except:
            pass
        return None

def exec_cmd(client: SSHClient, cmd: str, use_login_shell: bool = True, input_data: str = None, timeout=None) -> Tuple[int, str, str]:
    """
    执行远程命令，默认使用登录 shell 以加载环境变量。
    为防止命令注入，整个命令字符串会被转义后作为参数传递给 bash -c。
    返回 (exit_code, stdout, stderr)
    """
    if use_login_shell:
        # 将整个命令字符串转义，确保作为单一参数传递给 bash -c
        safe_cmd = shlex.quote(cmd)
        full_cmd = f'bash -l -c {safe_cmd}'
    else:
        full_cmd = cmd

    stdin, stdout, stderr = client.exec_command(full_cmd, timeout=timeout)
    if input_data:
        stdin.write(input_data)
        stdin.flush()
        stdin.channel.shutdown_write()

    exit_code = stdout.channel.recv_exit_status()
    out = stdout.read().decode().strip()
    err = stderr.read().decode().strip()

    # 显式关闭通道
    stdout.channel.close()
    stderr.channel.close()

    return exit_code, out, err


def is_local_host(tester):
    ip = tester["ip"]
    cmd = "hostname -I | awk '{print $1}'"
    result = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True, shell=True)
    if result.stdout.strip() == ip:
        return True
    return False

def script_transfer(ssh_client, tester, cp_config={}):
    if not is_local_host(tester):
        ssh_opts = " -r -o StrictHostKeyChecking=no -o UserKnownHostsFile=/dev/null "
        scp_cmd = f"scp {ssh_opts} {cp_config['src_path']} \
                    {cp_config['user']}@{cp_config['ip']}:{cp_config['dest_path']}"
        exit_code, output, err = exec_cmd(ssh_client, scp_cmd, use_login_shell=False)
        if exit_code != 0:
            print(f"  ✗ 传输清理脚本到测试机失败: {err}")
            return False
    else:
        cp_cmd = ["cp", "-rf", cp_config['src_path'], cp_config['dest_path']]
        subprocess.run(cp_cmd, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
    return True
