'use strict';

// DeepSeek Agent 接口：未配置密钥时不发起任何网络请求。
// 启用方式：设置环境变量 DEEPSEEK_API_KEY；
// 可选：MAHE_DEEPSEEK_MODEL 覆盖模型名，MAHE_DEEPSEEK_BASE 覆盖服务地址。

const DEFAULT_BASE = 'https://api.deepseek.com';
const DEFAULT_MODEL = 'deepseek-chat';
const KEY_ENV = 'DEEPSEEK_API_KEY';
const TIMEOUT_MS = 60000;

const SYSTEM_PROMPT =
  '你是 MAHE 分布式训练终端的中文助手。用户多为新手，请用简短、可执行的' +
  '中文回答：先给结论，再给 1-3 步操作。不要编造 MAHE 没有的功能。' +
  '你了解的概念：轮数(rounds)=参数聚合次数；每轮步数(k_steps)=每个节点' +
  '本地训练的 mini-batch 数；等效轮数(epoch)=全局处理样本数/数据集大小，' +
  '1~50 为正常区间。模型默认保存为 .npz 文件。';

class AgentUnavailable extends Error {}

function apiKey() {
  return (process.env[KEY_ENV] || '').trim();
}

function status() {
  const key = apiKey();
  return {
    enabled: Boolean(key),
    provider: 'deepseek',
    model: process.env.MAHE_DEEPSEEK_MODEL || DEFAULT_MODEL,
    base_url: process.env.MAHE_DEEPSEEK_BASE || DEFAULT_BASE,
    hint: key
      ? '已配置密钥，可直接对话'
      : `设置环境变量 ${KEY_ENV} 并重启引擎后启用`,
  };
}

async function ask(text, history) {
  const key = apiKey();
  if (!key) throw new AgentUnavailable(`未配置 ${KEY_ENV}，智能助手暂不可用`);
  const question = (text || '').trim();
  if (!question) throw new AgentUnavailable('请输入问题');

  const messages = [{ role: 'system', content: SYSTEM_PROMPT }];
  for (const item of (history || []).slice(-8)) {
    if (!item) continue;
    const role = item.role;
    const content = (item.content || '').trim();
    if ((role === 'user' || role === 'assistant') && content) {
      messages.push({ role, content });
    }
  }
  messages.push({ role: 'user', content: question });

  const base = (process.env.MAHE_DEEPSEEK_BASE || DEFAULT_BASE).replace(/\/+$/, '');
  const model = process.env.MAHE_DEEPSEEK_MODEL || DEFAULT_MODEL;
  const controller = new AbortController();
  const timer = setTimeout(() => controller.abort(), TIMEOUT_MS);
  let payload;
  try {
    const resp = await fetch(`${base}/chat/completions`, {
      method: 'POST',
      headers: {
        'Content-Type': 'application/json',
        Authorization: `Bearer ${key}`,
      },
      body: JSON.stringify({
        model,
        messages,
        temperature: 0.3,
        stream: false,
      }),
      signal: controller.signal,
    });
    if (!resp.ok) {
      const detail = (await resp.text()).slice(0, 300);
      throw new AgentUnavailable(`服务返回 ${resp.status}：${detail}`);
    }
    payload = await resp.json();
  } catch (err) {
    if (err instanceof AgentUnavailable) throw err;
    throw new AgentUnavailable(`请求失败：${err.message}`);
  } finally {
    clearTimeout(timer);
  }

  try {
    return String(payload.choices[0].message.content).trim();
  } catch {
    throw new AgentUnavailable(`响应格式异常：${JSON.stringify(payload).slice(0, 200)}`);
  }
}

module.exports = { AgentUnavailable, status, ask, DEFAULT_BASE, DEFAULT_MODEL };
