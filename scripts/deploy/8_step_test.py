#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""执行测试，包括CTP打流、TP打流和内存借用"""

import sys
import shlex
import yaml
from common import ssh_connect, exec_cmd
import threading
import time

def run_cmd(client, cmd, timeout, proxy=None):
    """执行带代理前缀的命令，返回布尔值（True=成功，False=失败）"""
    exit_code, output, err = exec_cmd(client, cmd, use_login_shell=False, timeout=timeout)
    print(output)
    if exit_code != 0:
        print(f"  命令失败: {cmd}\n  错误: {err}")
        return False
    return True

def run_urma_perftest(server_host, server_test_cmd, client_host, client_test_cmd):
    # 设置命令timeout=10s打流失败
    print(server_test_cmd)
    print(client_test_cmd)
    server_thread = threading.Thread(target=run_cmd, args=(server_host, server_test_cmd, 10))
    server_thread.start()
    time.sleep(1)
    res = run_cmd(client_host, client_test_cmd, 10)
    server_thread.join()
    return res

def main():
    if len(sys.argv) != 2:
        print("用法: python3 step_virtualization.py <config.yaml>")
        sys.exit(1)
    with open(sys.argv[1], 'r', encoding='utf-8') as f:
        config = yaml.safe_load(f)

    test_hosts = config.get("test_hosts", [])
    if not test_hosts and len(test_hosts) < 2:
        print("没有 test_hosts")
        sys.exit(0)

    all_ok = True
    server_host = ()  # 第一台设备作为服务端，其他设备均作为客户端
    for tester in test_hosts:
        ip = tester.get('ip')
        if not ip:
            print("警告: 测试机配置缺少 ip 字段，跳过")
            continue
        client = ssh_connect(tester)
        if not client:
            all_ok = False
            continue
        if not server_host:
            server_host = (ip, client)
            print(f"\n--- 测试机 {ip} 作为打流服务端 ---")
            continue

        print(f"\n--- 测试机 {ip} 裸设备 CTP 打流 ---")
        raw_ctp_cmd = "urma_perftest send_lat -n 10 -s 2 -I 128 -d udmac0d1e2 --tp_aware --ctp -p 0"
        if run_urma_perftest(server_host[1], raw_ctp_cmd, client, raw_ctp_cmd + f" -S {server_host[0]}"):
            print(f"\n--- 测试机 {ip} 裸设备 CTP 打流成功 ---")
        else:
            print(f"\n--- 测试机 {ip} 裸设备 CTP 打流失败 ---")
            all_ok = False

        print(f"\n--- 测试机 {ip} 裸设备 TP 打流 ---")
        raw_tp_cmd = "urma_perftest send_lat -n 10 -s 2 -I 128 -d udmac0d1e2 --tp_aware -p 0 --eid_idx 1"
        if run_urma_perftest(server_host[1], raw_tp_cmd, client, raw_tp_cmd + f" -S {server_host[0]}"):
            print(f"\n--- 测试机 {ip} 裸设备 TP 打流成功 ---")
        else:
            print(f"\n--- 测试机 {ip} 裸设备 TP 打流失败 ---")
            all_ok = False


        print(f"\n---测试机 {ip} bonding_dev 打流 ---")
        bondind_dev_cmd = f"urma_perftest write_bw -d bonding_dev_0 -K 1 -n 256 --ctp"
        if run_urma_perftest(server_host[1], bondind_dev_cmd, client, bondind_dev_cmd + f" -S {server_host[0]}"):
            print(f"\n---测试机 {ip} bonding_dev 打流成功 ---")
        else:
            print(f"\n---测试机 {ip} bonding_dev 打流失败 ---")
            all_ok = False

    if (server_host[1]):
        server_host[1].close()
    sys.exit(0 if all_ok else 1)


if __name__ == "__main__":
    main()
