#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""配置开机时自动安装驱动，确保 ubbase.sh 在系统启动时自动执行"""

import sys
import shlex
import base64
import yaml
from common import ssh_connect, exec_cmd, is_local_host, script_transfer
import os

def setup_autostart(local_client, tester, local_ubbase_path):
    ip = tester["ip"]
    user = tester["user"]
    target_script = "/opt/ubbase.sh"

    safe_ip = shlex.quote(ip)
    safe_user = shlex.quote(user)
    safe_local_ubbase = shlex.quote(local_ubbase_path)
    safe_target = shlex.quote(target_script)

    client = ssh_connect(tester)

    # 1. 删除原有脚本
    rm_cmd = f'rm -f {safe_target}'
    exec_cmd(client, rm_cmd, use_login_shell=False)

    # 2. scp 传输脚本
    cp_config = {"src_path": safe_local_ubbase, "dest_path": safe_target, "user": safe_user, "ip": safe_ip}
    if not script_transfer(local_client, tester, cp_config=cp_config):
        return False

    chmod_cmd = f'chmod +x {safe_target}'
    exec_cmd(client, chmod_cmd, use_login_shell=False)
    print(f"  ubbase.sh 已传输并设置可执行权限")

    # 3. 检查并配置 rc-local 开机自启
    check_enabled = f'systemctl is-enabled rc-local.service 2>/dev/null'
    exit_code, out, _ = exec_cmd(client, check_enabled, use_login_shell=False)
    if exit_code == 0 and out.strip() == "enabled":
        print("  rc-local.service 已启用，跳过配置")
    else:
        print("  rc-local.service 未启用，开始配置...")
        service_content = '''[Unit]
Description=/etc/rc.d/rc.local Compatibility
ConditionFileIsExecutable=/etc/rc.d/rc.local
After=network.target

[Service]
Type=forking
ExecStart=/etc/rc.d/rc.local start
TimeoutSec=0
RemainAfterExit=yes
StandardOutput=tty

[Install]
WantedBy=multi-user.target
'''
        # 将服务文件内容 base64 编码，避免转义问题
        encoded = base64.b64encode(service_content.encode()).decode()
        # 在测试机上创建临时文件
        remote_tmp = "/tmp/rc-local.service.b64"
        write_b64_cmd = f'echo {encoded} | base64 -d > {remote_tmp}'
        exit_code, _, err = exec_cmd(client, write_b64_cmd, use_login_shell=False)
        if exit_code != 0:
            print(f"  写入服务文件失败: {err}")
            return False
        mv_cmd = f'mv {remote_tmp} /etc/systemd/system/rc-local.service'
        exit_code, _, err = exec_cmd(client, mv_cmd, use_login_shell=False)
        if exit_code != 0:
            print(f"  移动服务文件失败: {err}")
            return False
        exec_cmd(client, f'systemctl daemon-reload', use_login_shell=False)
        exec_cmd(client, f'systemctl enable rc-local.service', use_login_shell=False)
        exec_cmd(client, f'systemctl start rc-local.service', use_login_shell=False)
        print("  rc-local.service 已配置并启用")

    # 4. 确保 /etc/rc.d/rc.local 存在并可执行
    ensure_rc_cmd = f'test -f /etc/rc.d/rc.local || touch /etc/rc.d/rc.local && chmod +x /etc/rc.d/rc.local'
    exit_code, _, err = exec_cmd(client, ensure_rc_cmd, use_login_shell=False)
    if exit_code != 0:
        print(f"  创建或设置 rc.local 权限失败: {err}")
        # 根据需求，可以继续或返回 False，这里选择继续（因为后续可能仍可追加）
    else:
        print("  /etc/rc.d/rc.local 已就绪")

    # 5. 检查 rc.local 中是否已包含 ubbase.sh 执行命令
    check_cmd = f'grep -qE \'(sh|bash) /opt/ubbase.sh\' /etc/rc.d/rc.local'
    exit_code, _, _ = exec_cmd(client, check_cmd, use_login_shell=False)
    if exit_code == 0:
        print("  /etc/rc.d/rc.local 中已存在 ubbase.sh 执行命令，跳过")
    else:
        append_cmd = f'echo \'sh /opt/ubbase.sh\' >> /etc/rc.d/rc.local'
        exit_code, _, err = exec_cmd(client, append_cmd, use_login_shell=False)
        if exit_code == 0:
            print("  已向 /etc/rc.d/rc.local 添加 ubbase.sh 执行命令")
        else:
            print(f"  添加命令失败: {err}")
            return False

    # 验证服务状态
    status_cmd = f'systemctl is-active rc-local.service'
    exit_code, out, _ = exec_cmd(client, status_cmd, use_login_shell=False)
    if exit_code == 0 and out.strip() == "active":
        print("  rc-local.service 运行正常")
    else:
        print("  rc-local.service 状态非 active，请手动检查")

    return True

def main():
    if len(sys.argv) != 2:
        print("用法: python3 step_autostart.py <config.yaml>")
        sys.exit(1)
    with open(sys.argv[1], 'r', encoding='utf-8') as f:
        config = yaml.safe_load(f)

    test_hosts = config.get("test_hosts", [])
    if not test_hosts:
        print("缺少 test_hosts")
        sys.exit(1)

    current_path = os.path.dirname(os.path.abspath(__file__))
    local_ubbase_path = f"{current_path}/ubbase.sh"

    local_ssh_client = None
    for tester in test_hosts:
        if is_local_host(tester):
            local_ssh_client = ssh_connect(tester)
            break

    all_ok = True
    for tester in test_hosts:
        ip = tester.get('ip')
        if not ip:
            print("警告: 测试机配置缺少 ip 字段，跳过")
            continue
        print(f"\n--- 测试机 {ip} 配置开机自启 ---")
        if not setup_autostart(local_ssh_client, tester, local_ubbase_path):
            all_ok = False
    sys.exit(0 if all_ok else 1)

if __name__ == "__main__":
    main()