#include "research/industry.hpp"
#include <cmath>
#include <stdexcept>

namespace cs {
namespace {
struct AluminumField {
    const char *key,*label,*unit,*group,*help;
    double min,max,example;
    int mode=-1;
};

// Examples are hypothetical assumptions for the remaining period, not market observations.
constexpr AluminumField fields[]={
    {"price","原铝结算价","元/吨","原铝定价","直接填预计不含税实现售价。",0,1e6,20000,0},
    {"shfe_price","沪铝含税均价","元/吨","原铝定价","剩余期间的含税基准，按合同定价窗口估计。",0,1e6,22500,1},
    {"shfe_premium","含税升贴水","元/吨","原铝定价","与沪铝报价同口径，贴水填负数。",-1e6,1e6,100,1},
    {"vat_pct","增值税率","%","原铝定价","按合同核对。含税价加升贴水后除以一加税率。",0,100,13,1},
    {"lme_price","伦铝均价","美元/吨","原铝定价","按合同选择现货或相应期限的美元均价。",0,1e6,2450,2},
    {"lme_premium","美元升贴水","美元/吨","原铝定价","不含税结算调整，贴水填负数。",-1e6,1e6,50,2},
    {"fx","美元兑人民币","元/美元","原铝定价","美元报价加升贴水后乘此汇率，按合同调整运保费等。",1e-6,1000,8,2},

    {"volume","原铝对外销量","万吨","原铝冶炼","仅计已对集团外销售的原铝。贸易转售可放入其他业务。",0,1e5,100},
    {"alumina_per_t","吨铝耗氧化铝","吨/吨","原铝冶炼","每吨原铝所耗氧化铝，口径需与单价一致。",0,100,1.9},
    {"alumina_self_pct","氧化铝自供比例","%","原铝冶炼","集团自产占冶炼用量的比例。其余按外购处理。",0,100,80},
    {"kwh_per_t","吨铝耗电","千瓦时/吨","原铝冶炼","每吨原铝耗电量。",0,1e6,13500},
    {"power_price","综合用电成本","元/千瓦时","原铝冶炼","以外购电不含税价和自备电实际成本加权。",0,100,0.4},
    {"anode_per_t","吨铝耗阳极","吨/吨","原铝冶炼","每吨原铝所耗预焙阳极。",0,100,0.5},
    {"anode_price","预焙阳极单价","元/吨","原铝冶炼","按不含税采购价或自制成本估计。",0,1e6,4000},
    {"smelting_cost","吨铝其他制造成本","元/吨","原铝冶炼","含折旧等，不含氧化铝、电力、阳极及期间费用。",0,1e6,1500},

    {"alumina_volume","氧化铝对外销量","万吨","氧化铝","不含供应集团原铝冶炼的数量。",0,1e5,50},
    {"alumina_price","氧化铝价格","元/吨","氧化铝","对外销售、外购及内部结算共用的不含税参考价。",0,1e6,3000},
    {"ore_per_t","吨氧化铝耗矿","吨/吨","氧化铝","每吨氧化铝所耗铝土矿，注意干湿基一致。",0,100,2.5},
    {"ore_self_pct","铝土矿自给率","%","氧化铝","集团自采占氧化铝耗矿量的比例。",0,100,60},
    {"refining_cost","吨氧化铝加工成本","元/吨","氧化铝","含烧碱、能源、人工及折旧等，不含铝土矿及期间费用。",0,1e6,1200},

    {"ore_volume","铝土矿对外销量","万吨","铝土矿","不含供应集团氧化铝生产的矿石。",0,1e6,20},
    {"ore_price","铝土矿价格","元/吨","铝土矿","对外销售、外购和内部结算共用的不含税参考价。",0,1e6,500},
    {"mining_cost","吨矿开采成本","元/吨","铝土矿","每吨自产矿的完全生产成本，含折旧，不含期间费用。",0,1e6,300},
    {"energy_revenue","能源及其他对外收入","亿元","能源及其他","包含未在前三个板块列示的对外收入，剔除内部供电等。",0,1e8,25},
    {"energy_cost","能源及其他对外成本","亿元","能源及其他","与上述对外收入匹配。自备电成本已计入吨铝用电成本。",0,1e8,20},

    {"metal_stock","原铝库存变化","万吨","库存核对","期末减期初，正数累库、负数去库。填零表示假设产销平衡。",-1e5,1e5,0},
    {"alumina_stock","氧化铝库存变化","万吨","库存核对","自产氧化铝期末减期初，按自产范围核对。",-1e5,1e5,0},
    {"ore_stock","铝土矿库存变化","万吨","库存核对","自产矿期末减期初，外购矿不计入。",-1e6,1e6,0},
    {"inventory_cost","库存结转成本差额","亿元","库存核对","已售货物账面成本与模型成本之差。增加成本填正，未调整填零。",-1e8,1e8,0}
};
}

json aluminum_fields(){
    auto out=json::array();
    for(const auto& f:fields){
        json item={{"key",f.key},{"label",f.label},{"unit",f.unit},{"group",f.group},
                   {"help",f.help},{"min",f.min},{"max",f.max},{"example",f.example}};
        if(f.mode>=0)item["modes"]=json::array({f.mode});
        out.push_back(std::move(item));
    }
    return out;
}

json aluminum_operations(const json& x){
    if(!x.contains("mode")||!x.at("mode").is_number())throw std::invalid_argument("请选择原铝定价方式");
    const auto mode=x.at("mode").get<double>();
    if(mode!=0&&mode!=1&&mode!=2)throw std::invalid_argument("原铝定价方式无效");
    const auto v=[&](const char* key){return x.at(key).get<double>();};
    for(const auto& f:fields){
        if(f.mode>=0&&f.mode!=mode)continue;
        if(!x.contains(f.key)||!x.at(f.key).is_number())
            throw std::invalid_argument(std::string("请填写")+f.label);
        const double n=v(f.key);
        if(!std::isfinite(n)||n<f.min||n>f.max)
            throw std::invalid_argument(std::string(f.label)+"超出允许范围");
    }
    const double price=mode==0?v("price"):mode==1?
        (v("shfe_price")+v("shfe_premium"))/(1+v("vat_pct")/100):
        (v("lme_price")+v("lme_premium"))*v("fx");
    if(price<0)throw std::invalid_argument("升贴水调整后原铝价格不能为负");

    // Match all upstream costs to the products actually sold externally.
    // A transfer is both upstream revenue and downstream material cost.
    const double metal=v("volume"),alumina=v("alumina_volume"),ore=v("ore_volume");
    const double aluminaRate=v("alumina_per_t"),oreRate=v("ore_per_t");
    const double aluminaShare=v("alumina_self_pct")/100,oreShare=v("ore_self_pct")/100;
    const double aluminaUsed=metal*aluminaRate,aluminaInternal=aluminaUsed*aluminaShare;
    const double oreUsed=(alumina+aluminaInternal)*oreRate,oreInternal=oreUsed*oreShare;
    const double aluminaPrice=v("alumina_price"),orePrice=v("ore_price");
    const double electricity=v("kwh_per_t")*v("power_price"),anodes=v("anode_per_t")*v("anode_price");
    const double conversion=electricity+anodes+v("smelting_cost");
    const double aluminumUnit=aluminaPrice*aluminaRate+conversion;
    const double aluminaUnit=orePrice*oreRate+v("refining_cost");
    const double mining=v("mining_cost");
    const auto amount=[](double tons10k,double yuan){return tons10k*yuan/10000;};
    const double rawSales=amount(metal,price),aluminaSales=amount(alumina,aluminaPrice);
    const double oreSales=amount(ore,orePrice);
    const double internal=amount(aluminaInternal,aluminaPrice)+amount(oreInternal,orePrice);
    const double revenue=rawSales+aluminaSales+oreSales+v("energy_revenue");
    // Directly use external purchases and actual manufacturing costs. This gives the
    // same consolidated result as subtracting internal transfers from segment costs.
    const double physicalCost=amount(metal,conversion)+amount(aluminaUsed-aluminaInternal,aluminaPrice)
        +amount(alumina+aluminaInternal,v("refining_cost"))+amount(oreUsed-oreInternal,orePrice)
        +amount(ore+oreInternal,mining)+v("energy_cost");
    const double cost=physicalCost+v("inventory_cost");
    if(cost<0)throw std::invalid_argument("库存结转调整后营业成本不能为负");

    // Inventory quantities explain physical output, not additional sales.
    const double metalOutput=metal+v("metal_stock");
    const double aluminaOutput=alumina+metalOutput*aluminaRate*aluminaShare+v("alumina_stock");
    const double oreOutput=ore+aluminaOutput*oreRate*oreShare+v("ore_stock");
    if(metalOutput<0||aluminaOutput<0||oreOutput<0)
        throw std::invalid_argument("库存变化使推算产量为负，请检查外销量、自供率与库存口径");

    json lines=json::array();
    auto line=[&](const char* label,double value,const char* unit="亿元"){
        lines.push_back({{"label",label},{"value",value},{"unit",unit}});
    };
    line("原铝不含税结算价",price,"元/吨");
    line("原铝推算产量",metalOutput,"万吨");
    line("氧化铝推算产量",aluminaOutput,"万吨");
    line("铝土矿推算产量",oreOutput,"万吨");
    line("已售产品折算自供铝土矿",oreInternal,"万吨");
    line("已售产品折算自供氧化铝",aluminaInternal,"万吨");
    line("吨铝电力成本",electricity,"元/吨");
    line("吨铝阳极成本",anodes,"元/吨");
    line("原铝分部吨成本",aluminumUnit,"元/吨");
    line("铝土矿对外收入",oreSales);
    line("铝土矿分部毛利",amount(ore+oreInternal,orePrice-mining));
    line("氧化铝对外收入",aluminaSales);
    line("氧化铝分部毛利",amount(alumina+aluminaInternal,aluminaPrice-aluminaUnit));
    line("原铝对外收入",rawSales);
    line("原铝分部毛利",rawSales-amount(metal,aluminumUnit));
    line("能源及其他对外收入",v("energy_revenue"));
    line("能源及其他分部毛利",v("energy_revenue")-v("energy_cost"));
    line("抵销前分部收入合计",revenue+internal);
    line("抵销前分部成本合计",physicalCost+internal);
    line("内部收入及成本各冲减",internal);
    line("库存结转成本调整",v("inventory_cost"));
    line("抵销及调整后毛利",revenue-cost);
    auto warnings=json::array({"内部供料按对外已售成品折算，内外使用同一参考价，配对收入与成本等额抵销。分部毛利为模型拆解。",
        "套保损益仅将未计入售价或成本的当期净额填入其他净收益，避免重复。"});
    if(v("metal_stock")||v("alumina_stock")||v("ore_stock"))
        warnings.push_back("产量按销量、生产耗用与库存变化推算，仅用于核对。未逐批计价，请另核库存结转成本及未实现内部损益。");
    if(mode==2)warnings.push_back("伦铝按美元升贴水与汇率折算，请另核对实际合同、运保费、关税和结算日期。");
    return {{"revenue",revenue},{"cost",cost},{"lines",std::move(lines)},{"warnings",std::move(warnings)},
            {"realized_price",price},{"internal",internal},{"metal_output",metalOutput},
            {"alumina_output",aluminaOutput},{"ore_output",oreOutput}};
}
}
