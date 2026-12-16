#!/bin/bash
# ============================================================
# 环境版本查询 - 用于查询各组件的版本
# ============================================================

# 颜色定义（用于提示信息）
RED='\033[0;31m'
GREEN='\033[0;32m'
YELLOW='\033[1;33m'
NC='\033[0m' # No Color

# 打印带颜色的信息
info() { echo -e "${GREEN}[INFO]${NC} $1"; }
warn() { echo -e "${YELLOW}[WARN]${NC} $1"; }
error() { echo -e "${RED}[ERROR]${NC} $1"; }

main()
{
    ubm_version=$(rpm -qa | grep -ai UBM)
    info "UBM版本：${ubm_version}"

    ube_version=$(rpm -qa | grep -ai UBEngine-mami)
    info "UBE版本：${ube_version}"

    umdk_version=$(rpm -qa | grep -ai umdk)
    info "umdk版本：${umdk_version}"

    kernel_version=$(uname -r)
    info "内核版本：${kernel_version}"

    ubs_comm_version=$(rpm -qa | grep -ai ubs-comm)
    info "ubs-comm版本：${ubs_comm_version}"

    ubs_engine_version=$(rpm -qa | grep -ai ubs-engine)
    info "ubs-engine版本：${ubs_engine_version}"

    ubs_mem_version=$(rpm -qa | grep -ai ubs-mem)
    info "ubs-mem版本：${ubs_mem_version}"

    bios_version=$(dmidecode -s bios-version)
    info "bios版本：${bios_version}"

    bios_config=$(cat /sys/bus/ub/ub_feature)
    info "bios ub 配置值： ${bios_config}"
}

main