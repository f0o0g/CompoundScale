#include "research/industry.hpp"
#include <cmath>
#include <limits>
#include <stdexcept>
#include <utility>

namespace cs {
namespace {
// One volume crossing the system boundary is counted once. The effective
// head covers the sequence of stations actually traversed by that water.
enum Scope { all, sales, inflow, rain, water };
struct Field {
    const char *key,*label,*unit,*group,*help;
    double low,high,example;
    Scope scope;
};
constexpr Field fields[]={
    {"power","预计售电量","亿千瓦时","售电量","填剩余期间对外结算电量，已扣厂用电等损耗。",0,1e6,520,sales},
    {"inflow","预计总来水量","亿立方米","来水量","填剩余期间入库总水量，流经多级电站的同一股水只计一次。",0,1e6,640,inflow},
    {"rainfall","流域平均降水量","毫米","降水与来水","填剩余期间累计的流域面平均降水，按面积加权。",0,50000,150,rain},
    {"area_km2","有效集水面积","平方公里","降水与来水","按流域边界去重，避免叠加上下游重叠面积。",0.001,1e7,900000,rain},
    {"runoff_pct","当期径流系数","%","降水与来水","本期降水中预计在本期汇入水库的比例，需结合季节与土壤含水量。",0,100,40,rain},
    {"base_inflow","其他来水量","亿立方米","降水与来水","如前期降雨形成的基流、融雪和区外调入水，避免重复计入当期径流。",0,1e6,100,rain},
    {"storage_start","期初蓄水量","亿立方米","蓄水与调度","剩余预测期开始时的合计蓄水量，前后口径应一致。",0,1e6,300,water},
    {"storage_end","期末蓄水量","亿立方米","蓄水与调度","预期年末蓄水量。蓄水增加会减少本期可下泄水量。",0,1e6,280,water},
    {"water_loss","其他耗水量","亿立方米","蓄水与调度","蒸发、取水等未计入径流系数的损失，不含弃水。",0,1e6,10,water},
    {"spill_pct","弃水及绕机比例","%","蓄水与调度","下泄水量中未通过机组做功的等效占比，部分梯级弃水按损失水头折算。",0,100,4,water},
    {"head_m","梯级等效净水头","米","发电与售电","按水流路径累计各站净水头，再按水量加权。剔除水力损失。",0.001,10000,350,water},
    {"efficiency_pct","机组综合效率","%","发电与售电","水轮机与发电机的综合能量转换率，厂用电另计。",0,100,90,water},
    {"loss_pct","发电至售电损耗率","%","发电与售电","厂用电及结算前损耗占发电量的比例。",0,100,2,water},
    {"tariff","平均结算电价","元/千瓦时","收入与成本","按售电量加权的不含税结算价，注意不同市场及合同电量。",0,10,0.28,all},
    {"other_revenue","其他对外收入","亿元","收入与成本","剩余期间未计入上述售电收入的合并对外营收，剔除内部交易。",0,1e6,15,all},
    {"opex","水电运营成本","亿元","收入与成本","剩余期间计入营业成本的运维、人工等，不含折旧和期间费用。",0,1e6,28,all},
    {"depreciation","水电折旧","亿元","收入与成本","剩余期间水电资产计入营业成本的折旧。",0,1e6,40,all},
    {"other_cost","其他营业成本","亿元","收入与成本","与其他对外收入相匹配的成本，含对应折旧，扣除内部交易。",0,1e6,12,all}
};
bool applies(Scope scope,int mode){
    switch(scope){
        case sales:return mode==0;
        case inflow:return mode==1;
        case rain:return mode==2;
        case water:return mode==1||mode==2;
        default:return true;
    }
}
}

json hydro_fields(){
    json out=json::array();
    for(const auto& f:fields){
        json spec={{"key",f.key},{"label",f.label},{"unit",f.unit},{"group",f.group},
                   {"help",f.help},{"min",f.low},{"max",f.high},{"example",f.example}};
        if(f.scope!=all)
            for(int mode=0;mode<=2;++mode)if(applies(f.scope,mode))spec["modes"].push_back(mode);
        out.push_back(std::move(spec));
    }
    return out;
}

json hydro_operations(const json& x){
    if(!x.contains("mode")||!x.at("mode").is_number()||!std::isfinite(x.at("mode").get<double>())||
       (x.at("mode")!=0&&x.at("mode")!=1&&x.at("mode")!=2))
        throw std::invalid_argument("请选择售电量、来水量或降水量模式");
    const auto mode=x.at("mode").get<int>();
    auto val=[&](const char* key){return x.at(key).get<double>();};
    for(const auto& f:fields){
        if(!applies(f.scope,mode))continue;
        if(!x.contains(f.key)||!x.at(f.key).is_number())
            throw std::invalid_argument(std::string("请填写")+f.label);
        const double v=val(f.key);
        if(!std::isfinite(v)||v<f.low||v>f.high)
            throw std::invalid_argument(std::string(f.label)+"超出允许范围");
    }
    json lines=json::array(),warnings=json::array();
    auto line=[&](const char* label,const char* unit,double value){
        lines.push_back({{"label",label},{"unit",unit},{"value",value}});
    };
    json result=json::object();
    double sold;
    if(mode==0){
        sold=val("power");
    }else{
        double incoming;
        if(mode==1)incoming=val("inflow");
        else{
            // 1 mm × 1 km² = 1,000 m³ = 0.00001 亿立方米.
            const double rainfall=val("rainfall")*val("area_km2")/1e5;
            const double runoff=rainfall*val("runoff_pct")/100;
            incoming=runoff+val("base_inflow");
            line("流域降水体积","亿立方米",rainfall);
            line("当期降水形成的来水","亿立方米",runoff);
            line("其他来水","亿立方米",val("base_inflow"));
            warnings.push_back("降水按当期径流系数估算，未模拟逐日汇流与时滞。请用同期来水校准，结果仅供情景测算。");
        }
        // USGS Circular 1308, https://pubs.usgs.gov/circ/2007/1308/
        const double start=val("storage_start"),end=val("storage_end"),loss=val("water_loss");
        const double released=incoming+(start-end)-loss;
        const double tolerance=16*std::numeric_limits<double>::epsilon()*(incoming+start+end+loss);
        if(released < -tolerance)
            throw std::invalid_argument("期末蓄水与其他耗水超过来水和期初蓄水之和，请核对水量平衡");
        const double discharge=std::abs(released)<=tolerance?0:released;
        const double usable=discharge*(1-val("spill_pct")/100);
        // USACE EM 1110-2-1420, 11-2 and 11-4. 9.81 × m³ × m gives kJ,
        // 3,600 kJ per kWh. The volume and energy both carry a 10^8 scale.
        const double generated=usable*9.81*val("head_m")*(val("efficiency_pct")/100)/3600;
        sold=generated*(1-val("loss_pct")/100);
        line("预计总来水","亿立方米",incoming);
        line("净蓄水增加量","亿立方米",end-start);
        line("其他耗水","亿立方米",loss);
        line("可下泄水量","亿立方米",discharge);
        line("等效弃水及绕机水量","亿立方米",discharge-usable);
        line("等效发电用水量","亿立方米",usable);
        line("预计发电量","亿千瓦时",generated);
        line("厂用电及结算前损耗","亿千瓦时",generated-sold);
        result["inflow"]=incoming;
        result["generation"]=generated;
        warnings.push_back("按梯级等效净水头与平均效率估算。请另核对检修、机组出力上限和实际调度约束。");
    }
    const double sales_revenue=sold*val("tariff");
    const double revenue=sales_revenue+val("other_revenue");
    const double cost=val("opex")+val("depreciation")+val("other_cost");
    line("预计售电量","亿千瓦时",sold);
    line("水电售电收入","亿元",sales_revenue);
    line("其他对外收入","亿元",val("other_revenue"));
    line("水电运营成本","亿元",val("opex"));
    line("水电折旧","亿元",val("depreciation"));
    line("其他营业成本","亿元",val("other_cost"));
    result.update({{"power",sold},{"power_revenue",sales_revenue},{"revenue",revenue},{"cost",cost},
                   {"lines",std::move(lines)},{"warnings",std::move(warnings)}});
    return result;
}
}
