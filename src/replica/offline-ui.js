(() => {
  // 轻量隐藏云端入口：只在加载后做两次精确扫描，仅查 button/a 的 textContent，不触发全文档 reflow。
  const HIDE_TEXT = [
    '点击登录同步', '赞助支持', '感谢榜单', 'AI 未登录', 'AI 出装建议', '积分明细',
    '去登录', '使用引导未完成', '加入我们', '打开会话', '运行自查', '打开工单',
    '助手会话', '问题自查', '反馈工单', '使用引导', '投稿', '公告', '微信群', 'QQ群', '赞助',
  ];
  const apply = () => {
    for (const el of document.querySelectorAll('button, a')) {
      if (el.style.display === 'none') continue;
      const t = (el.textContent || '').trim();
      if (t && t.length <= 24 && HIDE_TEXT.includes(t)) {
        el.style.setProperty('display', 'none', 'important');
      }
    }
  };
  setTimeout(apply, 250);
  setTimeout(apply, 1500);
})();
