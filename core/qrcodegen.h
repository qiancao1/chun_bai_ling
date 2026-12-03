#pragma once

// ==================== 本地二维码生成（无网络、无第三方库） ====================
//
// 只实现扫码登录需要的部分：字节模式（UTF-8）、纠错等级 L、版本 1~9、8 种掩码择优。
// 与项目里的 Python 版（插件 qrcode_mini.py）算法完全一致，输出矩阵逐格可比。
//
// 分层：
//   · 核心算法：纯 C++ 标准库，不依赖 Qt —— 可以单独编译验证
//   · Qt 封装：只有 generate() / toPixmap() 用 QImage / QPixmap
//     定义 QC_QRCODE_NO_QT 可裁掉 Qt 部分（做单元测试时用）
//
// 用法：
//     QPixmap pm = QrCodeGen::toPixmap(url, 8, 4);      // 8 倍放大 + 4 格静区
//     label->setPixmap(pm);                              // 显示时务必用 FastTransformation

#include <cstdint>
#include <string>
#include <vector>

namespace QrCodeGen {

// 生成二维码矩阵（不含静区）。成功返回 size*size 的 0/1 数组（行优先，1=黑），
// 失败（内容超出本实现支持的版本）返回空数组。
std::vector<uint8_t> encodeMatrix(const std::string &utf8Text, int *outSize = nullptr);

} // namespace QrCodeGen

#ifndef QC_QRCODE_NO_QT

#include <QImage>
#include <QPixmap>
#include <QString>

namespace QrCodeGen {

// 渲染成 QImage（8 位灰度）。scale = 每个模块的像素边长，border = 静区格数（标准要求 4）。
// 失败返回空 QImage。
QImage generate(const QString &text, int scale = 8, int border = 4);

// 直接给 QPixmap 的便捷封装。
QPixmap toPixmap(const QString &text, int scale = 8, int border = 4);

// 自动选「最大的整数倍」缩放，使总边长不超过 maxPx。
// 二维码必须整数倍缩放 —— 非整数倍（比如 424 → 300）会让模块边缘发虚，影响识别率。
QPixmap toPixmapFit(const QString &text, int maxPx, int border = 4);

} // namespace QrCodeGen

#endif // QC_QRCODE_NO_QT
