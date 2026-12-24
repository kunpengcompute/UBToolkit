#!/bin/bash
# ============================================================
# 环境清理脚本 - 用于卸载鲲鹏超节点相关组件
# 包含虚拟化相关组件 ，共 14 个组件
# 用法：以 root 用户运行，按照提示输入要清理的组件编号
# ============================================================

set -e  # 遇到错误时退出，但卸载过程中部分错误会被捕获继续

# 颜色定义（用于提示信息）
RED='\033[0;31m'
GREEN='\033[0;32m'
YELLOW='\033[1;33m'
NC='\033[0m' # No Color

# 打印带颜色的信息
info() { echo -e "${GREEN}[INFO]${NC} $1"; }
warn() { echo -e "${YELLOW}[WARN]${NC} $1"; }
error() { echo -e "${RED}[ERROR]${NC} $1"; }

# ----------------------------- 步骤定义 -----------------------------
# 步骤1：卸载 openstack
step1_query() {
    rpm -qa | grep ubs-open || true
}
step1_uninstall() {
    local pkgs=$(rpm -qa | grep ubs-open)
    if [[ -n "$pkgs" ]]; then
        for pkg in $pkgs; do
            info "卸载 $pkg"
            rpm -e --nodeps "$pkg" || warn "卸载 $pkg 失败"
        done
    else
        warn "未找到 ubs-open 相关包"
    fi
}

# 步骤2：卸载 virtagent
step2_query() {
    rpm -qa | grep ubs-engine-virtagent || true
}
step2_uninstall() {
    local pkgs=$(rpm -qa | grep ubs-engine-virtagent)
    if [[ -n "$pkgs" ]]; then
        for pkg in $pkgs; do
            info "卸载 $pkg"
            rpm -e --nodeps "$pkg" || warn "卸载 $pkg 失败"
        done
    else
        warn "未找到 ubs-engine-virtagent 相关包"
    fi
}

# 步骤3：卸载 mempooling
step3_query() {
    rpm -qa | grep rmrs || true
}
step3_uninstall() {
    local pkgs=$(rpm -qa | grep rmrs)
    if [[ -n "$pkgs" ]]; then
        for pkg in $pkgs; do
            info "卸载 $pkg"
            rpm -e --nodeps "$pkg" || warn "卸载 $pkg 失败"
        done
    else
        warn "未找到 ubs-engine-rmrs 相关包"
    fi
}

# 步骤4：卸载 ham
step4_query() {
    rpm -qa | grep ham || true
}
step4_uninstall() {
    local pkgs=$(rpm -qa | grep ham)
    if [[ -n "$pkgs" ]]; then
        for pkg in $pkgs; do
            info "卸载 $pkg"
            rpm -e --nodeps "$pkg" || warn "卸载 $pkg 失败"
        done
    else
        warn "未找到 ham 相关包"
    fi
}

# 步骤5：卸载 ubturbo
step5_query() {
    rpm -qa | grep ubturbo || true
}
step5_uninstall() {
    local pkgs=$(rpm -qa | grep ubturbo)
    if [[ -n "$pkgs" ]]; then
        for pkg in $pkgs; do
            info "卸载 $pkg"
            rpm -e --nodeps "$pkg" || warn "卸载 $pkg 失败"
        done
    else
        warn "未找到 ubturbo 相关包"
    fi
}

# 步骤6：卸载 UBSMD (新增)
step6_query() {
    rpm -qa | grep ubs-mem || true
}
step6_uninstall() {
    local pkgs=$(rpm -qa | grep ubs-mem)
    if [[ -n "$pkgs" ]]; then
        for pkg in $pkgs; do
            info "卸载 $pkg"
            rpm -e --nodeps "$pkg" || warn "卸载 $pkg 失败"
        done
    else
        warn "未找到 ubs-mem 相关包"
    fi
}

# 步骤7：卸载 UBSE (原步骤6)
step7_pre() {
    info "停止 ubse 服务"
    systemctl stop ubse 2>/dev/null || warn "停止 ubse 服务失败（服务可能不存在）"
}
step7_query() {
    rpm -qa | grep ubs-engine || true
}
step7_uninstall() {
    local pkgs=$(rpm -qa | grep ubs-engine)
    if [[ -n "$pkgs" ]]; then
        for pkg in $pkgs; do
            info "卸载 $pkg"
            rpm -e --nodeps "$pkg" || warn "卸载 $pkg 失败"
        done
    else
        warn "未找到 ubs-engine 相关包"
    fi
}

# 步骤8：卸载 HCOM (原步骤7)
step8_query() {
    rpm -qa | grep ubs-com || true
}
step8_uninstall() {
    local pkgs=$(rpm -qa | grep ubs-com)
    if [[ -n "$pkgs" ]]; then
        for pkg in $pkgs; do
            info "卸载 $pkg"
            rpm -e --nodeps "$pkg" || warn "卸载 $pkg 失败"
        done
    else
        warn "未找到 ubs-com 相关包"
    fi
}

# 步骤9：卸载 UBM (原步骤8)
step9_pre() {
    info "停止 ubm 服务"
    systemctl stop ubm 2>/dev/null || warn "停止 ubm 服务失败（服务可能不存在）"
}
step9_query() {
    rpm -qa | grep UBM || true
}
step9_uninstall() {
    local pkgs=$(rpm -qa | grep UBM)
    if [[ -n "$pkgs" ]]; then
        for pkg in $pkgs; do
            info "卸载 $pkg"
            rpm -e --nodeps "$pkg" || warn "卸载 $pkg 失败"
        done
    else
        warn "未找到 UBM 相关包"
    fi
}

# 步骤10：卸载 UBE (原步骤9)，含 mami 内核态模块
step10_pre() {
    info "停止 mami 服务"
    systemctl stop mami 2>/dev/null || warn "停止 mami 服务失败（服务可能不存在）"
}
step10_query() {
    rpm -qa | grep -e UBE -e ubfm || true
}
step10_uninstall() {
    # 卸载 mami 内核态模块（按加载的逆序 rmmod）
    info "卸载 mami 内核态模块:"
    for mod in drv_xshmem drv_auth mami_linkcom mami_mctrlq mami_fmdevm mami_ubfabric; do
        if lsmod | grep -q "^${mod}"; then
            if modprobe -r "$mod" 2>/dev/null; then
                info "  已卸载模块 $mod"
            else
                warn "  卸载模块 $mod 失败（可能仍被使用）"
            fi
        fi
    done
    local pkgs=$(rpm -qa | grep -e UBE -e ubfm)
    if [[ -n "$pkgs" ]]; then
        for pkg in $pkgs; do
            info "卸载 $pkg"
            rpm -e --nodeps "$pkg" || warn "卸载 $pkg 失败"
        done
    else
        warn "未找到 UBE 相关包"
    fi
}

# 步骤11：卸载 sysSentry (原步骤10)
step11_query() {
    local pkgs1=$(rpm -qa | grep sysSentry || true)
    local pkgs2=$(rpm -qa | grep sentry_msg_monitor || true)
    local pkgs3=$(rpm -qa | grep libxalarm || true)
    echo "$pkgs1 $pkgs2 $pkgs3" | xargs -n1 | sort -u
}
step11_uninstall() {
    local pkgs=$(rpm -qa | grep -E "libxalarm|sysSentry|sentry_msg_monitor" || true)
    if [[ -n "$pkgs" ]]; then
        for pkg in $pkgs; do
            info "卸载 $pkg"
            rpm -e --nodeps "$pkg" || warn "卸载 $pkg 失败"
        done
    else
        warn "未找到 sysSentry 或 sentry_msg_monitor 相关包"
    fi
}

# 步骤12：卸载 obmm (原步骤11)
step12_query() {
    rpm -qa | grep obmm || true
}
step12_uninstall() {
    local pkgs=$(rpm -qa | grep obmm)
    if [[ -n "$pkgs" ]]; then
        for pkg in $pkgs; do
            info "卸载 $pkg"
            rpm -e --nodeps "$pkg" || warn "卸载 $pkg 失败"
        done
    else
        warn "未找到 obmm 相关包"
    fi
}

# 步骤13：卸载 urma (原步骤12)
step13_query() {
    rpm -qa | grep urma || true
}
step13_uninstall() {
    local pkgs=$(rpm -qa | grep "umdk" || true)
    if [[ -n "$pkgs" ]]; then
        for pkg in $pkgs; do
            info "卸载 $pkg (umdk 相关包)"
            rpm -e --nodeps "$pkg" || warn "卸载 $pkg 失败"
        done
    else
        warn "未找到 umdk 相关包"
    fi
}

# 步骤14：卸载海思驱动 (原步骤13)
step14_query() {
    local pkgs1=$(rpm -qa | grep libummu || true)
    local pkgs2=$(rpm -qa | grep libcdma || true)
    local pkgs3=$(rpm -qa | grep ubctl || true)
    local pkgs4=$(rpm -qa | grep ubutils || true)
    echo "$pkgs1 $pkgs2 $pkgs3 $pkgs4" | xargs -n1 | sort -u
}
step14_uninstall() {
    local pkgs=$(rpm -qa | grep -E "libummu|libcdma|ubctl|ubutils" || true)
    if [[ -n "$pkgs" ]]; then
        for pkg in $pkgs; do
            info "卸载 $pkg"
            rpm -e --nodeps "$pkg" || warn "卸载 $pkg 失败"
        done
    else
        warn "未找到海思驱动相关包 (libummu/libcdma/ubctl/ubutils)"
    fi
}

# 步骤元数据数组
declare -A STEP_NAME=(
    [1]="卸载 openstack"
    [2]="卸载 virtagent"
    [3]="卸载 mempooling"
    [4]="卸载 ham"
    [5]="卸载 Ubturbo"
    [6]="卸载 UBSMD"
    [7]="卸载 UBSE"
    [8]="卸载 HCOM"
    [9]="卸载 UBM"
    [10]="卸载 UBE"
    [11]="卸载 sysSentry"
    [12]="卸载 obmm"
    [13]="卸载 urma"
    [14]="卸载海思驱动"
)

# 预检 root 权限
if [[ $EUID -ne 0 ]]; then
    error "请使用 root 用户执行此脚本"
    exit 1
fi

# ----------------------------- 展示卸载清单 -----------------------------
echo -e "${GREEN}========== 环境清理脚本 ==========${NC}"
echo "可清理的组件如下："
for i in {1..14}; do
    echo "  ${i}. ${STEP_NAME[$i]}"
done
echo ""

# ----------------------------- 获取用户输入 -----------------------------
read -p "请输入要清理的组件编号（例如 1-7、8,11、9 等）: " input
input=$(echo "$input" | tr -d ' ')   # 移除空格

# 解析输入，生成序号列表
declare -a selected_steps
parse_selection() {
    local IFS=','
    local parts=($1)
    for part in "${parts[@]}"; do
        if [[ $part =~ ^([0-9]+)-([0-9]+)$ ]]; then
            start=${BASH_REMATCH[1]}
            end=${BASH_REMATCH[2]}
            if [[ $start -gt $end ]]; then
                error "顺序错误：${start}-${end} 范围无效，请使用从小到大的顺序（如 1-8）"
                exit 1
            fi
            for ((i=start; i<=end; i++)); do
                if [[ $i -ge 1 && $i -le 14 ]]; then
                    selected_steps+=($i)
                else
                    warn "忽略超出范围的编号：$i"
                fi
            done
        elif [[ $part =~ ^[0-9]+$ ]]; then
            num=$part
            if [[ $num -ge 1 && $num -le 14 ]]; then
                selected_steps+=($num)
            else
                warn "忽略超出范围的编号：$num"
            fi
        else
            error "无效输入格式：$part"
            exit 1
        fi
    done
}
parse_selection "$input"

# 去重并保持原有顺序
declare -A seen
unique_steps=()
for step in "${selected_steps[@]}"; do
    if [[ -z ${seen[$step]} ]]; then
        seen[$step]=1
        unique_steps+=($step)
    fi
done
selected_steps=("${unique_steps[@]}")

if [[ ${#selected_steps[@]} -eq 0 ]]; then
    error "未选择任何有效的清理项"
    exit 1
fi

info "已选择清理项: ${selected_steps[*]}"

# ----------------------------- 查询并收集每个步骤的包 -----------------------------
echo ""
info "正在查询选中的组件所对应的软件包..."

declare -A step_packages

collect_packages() {
    local step=$1
    local query_result=""
    case $step in
        1) query_result=$(step1_query);;
        2) query_result=$(step2_query);;
        3) query_result=$(step3_query);;
        4) query_result=$(step4_query);;
        5) query_result=$(step5_query);;
        6) query_result=$(step6_query);;
        7) query_result=$(step7_query);;
        8) query_result=$(step8_query);;
        9) query_result=$(step9_query);;
        10) query_result=$(step10_query);;
        11) query_result=$(step11_query);;
        12) query_result=$(step12_query);;
        13) query_result=$(step13_query);;
        14) query_result=$(step14_query);;
        *) return ;;
    esac
    if [[ -n "$query_result" ]]; then
        step_packages[$step]="$query_result"
    else
        warn "步骤 $step (${STEP_NAME[$step]}) 未找到任何匹配的软件包"
        step_packages[$step]=""
    fi
}

for step in "${selected_steps[@]}"; do
    collect_packages $step
done

# 统计是否有任何包需要清理
total_pkgs=0
for step in "${selected_steps[@]}"; do
    pkgs="${step_packages[$step]}"
    if [[ -n "$pkgs" ]]; then
        count=$(echo "$pkgs" | grep -c '^')
        total_pkgs=$((total_pkgs + count))
    fi
done

if [[ $total_pkgs -eq 0 ]]; then
    warn "所有选中的组件均未找到已安装的软件包，无需清理。"
    exit 0
fi

# ----------------------------- 按步骤分组展示软件包 -----------------------------
echo ""
echo -e "${YELLOW}即将清理以下软件包（按步骤分组）：${NC}"
# 对选中的步骤进行数字排序（升序）
IFS=$'\n' sorted_steps=($(sort -n <<<"${selected_steps[*]}"))
unset IFS
for step in "${sorted_steps[@]}"; do
    pkgs="${step_packages[$step]}"
    if [[ -n "$pkgs" ]]; then
        echo -e "\n${STEP_NAME[$step]} 查询的包如下："
        echo "$pkgs"
    fi
done

echo ""
read -p "是否确认卸载上述软件包？(y/N): " confirm
if [[ ! "$confirm" =~ ^[Yy]$ ]]; then
    info "用户取消操作，退出脚本。"
    exit 0
fi

# ----------------------------- 执行卸载 -----------------------------
echo ""
info "开始执行卸载操作..."

# 按用户选择的原始顺序执行卸载（可能是乱序，但尊重用户意图）
for step in "${selected_steps[@]}"; do
    echo ""
    info "正在处理步骤 $step: ${STEP_NAME[$step]}"

    # 执行卸载前的准备（停止服务等）
    case $step in
        7) step7_pre ;;   # UBSE 需要提前停止服务
        9) step9_pre ;;   # UBM 需要停止服务
        10) step10_pre ;; # UBE 需要停止服务
        *) ;;
    esac

    # 执行卸载
    case $step in
        1) step1_uninstall ;;
        2) step2_uninstall ;;
        3) step3_uninstall ;;
        4) step4_uninstall ;;
        5) step5_uninstall ;;
        6) step6_uninstall ;;
        7) step7_uninstall ;;
        8) step8_uninstall ;;
        9) step9_uninstall ;;
        10) step10_uninstall ;;
        11) step11_uninstall ;;
        12) step12_uninstall ;;
        13) step13_uninstall ;;
        14) step14_uninstall ;;
    esac
done

echo ""
info "环境清理脚本执行完毕。"
