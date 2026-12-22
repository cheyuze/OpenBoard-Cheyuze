// The calculator's own translation API keeps saved layouts and commands unchanged.
Sankore.Util.I18N.catalogs.set("zh", {
    layout: { classic_name: "基础计算器", new_name: "新计算器" },
    text: { del: "退格", comma: "." },
    command: {
        zero: "数字 0", one: "数字 1", two: "数字 2", three: "数字 3", four: "数字 4",
        five: "数字 5", six: "数字 6", seven: "数字 7", eight: "数字 8", nine: "数字 9",
        plus: "加", minus: "减", times: "乘", divide: "除", euclidean_divide: "带余除法",
        equal: "等于", comma: "小数点", open_parenthesis: "左括号", close_parenthesis: "右括号",
        op: "常量运算", memory_add: "记忆加", memory_sub: "记忆减", memory_recall: "读取记忆",
        memory_clear: "清除记忆", clear: "清空", left: "左移", right: "右移", del: "退格"
    },
    controls: { editor: "编辑", reset: "重置" },
    editor: {
        run_button: "使用", remove_alert: "删除此计算器？",
        layout_name: { label: "名称" }, layout_description: { label: "说明" },
        assignation: {
            enabled: "点选按键进行编辑", disabled: "此计算器不可编辑",
            text: { label: "显示文字" }, command: { label: "功能" },
            use_limit: { label: "可用次数", help: "填 0 禁用，留空不限制" }
        }
    },
    error: { common: "计算错误", zero_division: "除数不能为 0" }
});
