#include "valuation/liquidity.hpp"
#include <cmath>
#include <limits>
#include <stdexcept>
#include <utility>

namespace cs {
namespace {
double amount(const json& obj,const char* key,const std::string& label,double minimum=0){
    if(!obj.contains(key))throw std::invalid_argument("缺少"+label);
    const auto& value=obj.at(key);
    if(!value.is_number())throw std::invalid_argument(label+"必须为数字");
    const double x=value.get<double>();
    if(!std::isfinite(x)||x<minimum||x>1e9)
        throw std::invalid_argument(label+"超出允许范围");
    return x;
}

// 按参与运算的金额估算舍入误差，避免把收支相抵后的尾差当作缺口。
double tolerance(double scale){
    return scale*64*std::numeric_limits<double>::epsilon();
}
}

json liquidity(const json& input){
    double balance=amount(input,"cash","期初可用现金");
    if(!input.contains("months")||!input.at("months").is_array())
        throw std::invalid_argument("请提供逐月收支数组");
    const auto& months=input.at("months");
    if(months.size()!=12&&months.size()!=24&&months.size()!=36)
        throw std::invalid_argument("请提供 12、24 或 36 个月的收支");

    auto rows=json::array();
    json first_gap=nullptr,peak_month=nullptr;
    double peak_gap=0,scale=balance;
    double total_principal=0,total_interest=0,total_capex=0,total_ocf=0;
    int month=0;
    for(const auto& row:months){
        const auto label="第 "+std::to_string(++month)+" 月";
        if(!row.is_object())throw std::invalid_argument(label+"收支必须为对象");
        const double principal=amount(row,"principal",label+"到期本金");
        const double interest=amount(row,"interest",label+"应付利息");
        const double capex=amount(row,"capex",label+"必要资本开支");
        const double ocf=amount(row,"ocf",label+"付息前经营净流入",-1e9);
        total_principal+=principal;
        total_interest+=interest;
        total_capex+=capex;
        total_ocf+=ocf;

        // 不假设缺口自动补足，负余额继续结转到下月。
        const double outflow=principal+interest+capex;
        const double volume=std::abs(ocf)+outflow;
        const double net=std::abs(ocf-outflow)<=tolerance(volume)?0:ocf-outflow;
        balance+=net;
        if(net!=0)scale+=volume;
        if(std::abs(balance)<=tolerance(scale)){
            balance=0;
            scale=0;
        }
        const double gap=balance<0?-balance:0;
        if(gap>0&&first_gap.is_null())first_gap=month;
        if(gap>peak_gap+tolerance(scale)){
            peak_gap=gap;
            peak_month=month;
        }
        rows.push_back({{"month",month},{"net_flow",net},{"balance",balance},{"gap",gap}});
    }
    return {{"rows",std::move(rows)},{"peak_gap",peak_gap},{"peak_month",peak_month},
            {"first_gap",first_gap},{"ending_cash",balance},{"total_principal",total_principal},
            {"total_interest",total_interest},{"total_capex",total_capex},{"total_ocf",total_ocf}};
}
}
