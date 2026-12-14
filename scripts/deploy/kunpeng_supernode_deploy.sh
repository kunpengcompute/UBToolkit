#!/bin/bash

# ===============================================
# 统一入口脚本 - kunpeng_supernode_install.sh
# ===============================================

usage() {
    echo "使用方法: $0 [all | kernel | repo | urma | ub_driver | syssentry | ubm_ube | ubse]"
    echo "示例:"
    echo "  $0 all          # 顺序执行所有安装脚本"
    echo "  $0 kernel       # 仅更新内核"
    echo "  $0 ubse         # 仅安装 UBSE 组件"
    exit 1
}

prepare_python_env()
{
    pip_mirror=https://pypi.tuna.tsinghua.edu.cn/simple
    proxy=$(sed -n 's/^proxy:[[:space:]]*//p' config.yaml)
    python3 -m pip show pyyaml >/dev/null 2>&1
    [ $? -eq 0 ] || pip3 install pyyaml --proxy $proxy -i $pip_mirror
    python3 -m pip show paramiko >/dev/null 2>&1
    [ $? -eq 0 ] || pip3 install paramiko --proxy $proxy -i $pip_mirror
}
# --- 主逻辑 ---
[ $# -eq 0 ] && usage

prepare_python_env

case $1 in
    "all")
        python3 0_env_prepare.py config.yaml && \
        python3 1_env_clean.py config.yaml && \
        python3 2_kernel_update.py config.yaml && \
        python3 3_install_ub_driver.py config.yaml && \
        python3 4_install_UBM_UBE.py config.yaml && \
        python3 5_install_UBS_core.py config.yaml && \
        python3 6_auto_startup_on_boot.py config.yaml && \
        python3 8_step_test.py config.yaml

        echo -e "\n\033[0;32m全部任务执行完毕！\033[0m"
        ;;
    "prepare")    python3 0_env_prepare.py config.yaml;;
    "clean")      python3 1_env_clean.py config.yaml;;
    "kernel")     python3 2_kernel_update.py config.yaml ;;
    "ub_driver")  python3 3_install_ub_driver.py config.yaml ;;
    "ubm_ube")    python3 4_install_UBM_UBE.py config.yaml ;;
    "ubs_core")   python3 5_install_UBS_core.py config.yaml ;;
    "autostart")  python3 6_auto_startup_on_boot.py config.yaml;;
    "virtual")    python3 7_install_virtualization.py config.yaml;;
    "test")       python3 8_step_test.py config.yaml;;
    "check")      python3 env_check.py config.yaml;;
    *)            usage ;;
esac
