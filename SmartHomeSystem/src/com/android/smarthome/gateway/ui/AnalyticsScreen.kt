package com.android.smarthome.gateway.ui

import androidx.compose.animation.*
import androidx.compose.animation.core.*
import androidx.compose.foundation.*
import androidx.compose.foundation.gestures.detectTapGestures
import androidx.compose.foundation.layout.*
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.LazyRow
import androidx.compose.foundation.lazy.items
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.*
import androidx.compose.runtime.*
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.geometry.Size
import androidx.compose.ui.graphics.*
import androidx.compose.ui.graphics.drawscope.Stroke
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.text.font.FontFamily
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import com.android.smarthome.data.TelemetryReading
import kotlin.math.cos
import kotlin.math.sin

enum class MetricType(
    val titleVi: String,
    val titleEn: String,
    val unit: String,
    val primaryColor: Color,
    val normalRange: String
) {
    TEMPERATURE("Nhiệt độ", "Temperature", "°C", Color(0xFFF97316), "20 - 28 °C"),
    HUMIDITY("Độ ẩm", "Humidity", "%", Color(0xFF06B6D4), "45 - 65 %"),
    CO_GAS("Khí CO", "CO Gas", "ppm", Color(0xFFEF4444), "< 9.0 ppm"),
    PM25("Bụi mịn PM2.5", "Dust PM2.5", "µg/m³", Color(0xFFA855F7), "< 25 µg/m³"),
    PRESSURE("Áp suất khí quyển", "Atm Pressure", "hPa", Color(0xFF3B82F6), "1010 - 1016 hPa"),
    AQI("Chất lượng KK (AQI)", "Air Quality (AQI)", "AQI", Color(0xFF10B981), "< 50 (Tốt/Good)"),
    ENERGY("Năng lượng tiêu thụ", "Energy Consumption", "kWh", Color(0xFFEAB308), "1.2 - 3.8 kWh")
}

enum class TimePeriod(val titleVi: String, val titleEn: String) {
    HOURS_24("24 Giờ", "24 Hours"),
    DAYS_7("7 Ngày", "7 Days"),
    DAYS_30("30 Ngày", "30 Days"),
    REALTIME("Trực tiếp", "Real-time")
}

@Composable
fun AnalyticsScreen(
    state: SmartHomeController.State
) {
    var selectedMetric by remember { mutableStateOf(MetricType.TEMPERATURE) }
    var selectedPeriod by remember { mutableStateOf(TimePeriod.HOURS_24) }
    var hoveredIndex by remember { mutableStateOf<Int?>(null) }

    // Aggregate telemetry from all nodes if available
    val telemetryMap = state.homeState.snapshot?.nodes?.mapNotNull { it.latestReading } ?: emptyList()
    val latestTelemetry = telemetryMap.firstOrNull()

    // Sample dataset based on metric & period
    val chartData = remember(selectedMetric, selectedPeriod) {
        generateTelemetryHistory(selectedMetric, selectedPeriod, latestTelemetry)
    }

    val minVal = chartData.minOrNull() ?: 0f
    val maxVal = chartData.maxOrNull() ?: 100f
    val avgVal = if (chartData.isNotEmpty()) chartData.average().toFloat() else 0f
    val currentVal = chartData.lastOrNull() ?: 0f

    LazyColumn(
        Modifier
            .fillMaxSize()
            .padding(18.dp),
        verticalArrangement = Arrangement.spacedBy(16.dp)
    ) {
        // Header Section
        item {
            Row(
                Modifier.fillMaxWidth(),
                horizontalArrangement = Arrangement.SpaceBetween,
                verticalAlignment = Alignment.CenterVertically
            ) {
                Column {
                    Text(
                        tr("TRUNG TÂM PHÂN TÍCH & ĐO LƯỜNG", "ANALYTICS & TELEMETRY CENTER"),
                        color = SmartHomeColors.Accent,
                        fontSize = 11.sp,
                        fontWeight = FontWeight.Bold,
                        letterSpacing = 1.2.sp
                    )
                    Text(
                        tr("Biểu Đồ Trạng Thái Cảm Biến & Năng Lượng", "Sensor Status & Energy Telemetry"),
                        color = SmartHomeColors.TextPrimary,
                        fontSize = 20.sp,
                        fontWeight = FontWeight.Bold
                    )
                }

                // Time Period Selector Pills
                Row(
                    Modifier
                        .clip(RoundedCornerShape(14.dp))
                        .background(SmartHomeColors.CardAlt)
                        .border(1.dp, SmartHomeColors.Stroke, RoundedCornerShape(14.dp))
                        .padding(4.dp),
                    horizontalArrangement = Arrangement.spacedBy(4.dp)
                ) {
                    TimePeriod.entries.forEach { period ->
                        val isSelected = period == selectedPeriod
                        Box(
                            Modifier
                                .clip(RoundedCornerShape(10.dp))
                                .background(if (isSelected) SmartHomeColors.Accent else Color.Transparent)
                                .clickable { selectedPeriod = period }
                                .padding(horizontal = 12.dp, vertical = 6.dp)
                        ) {
                            Text(
                                tr(period.titleVi, period.titleEn),
                                color = if (isSelected) SmartHomeColors.Background else SmartHomeColors.TextSecondary,
                                fontSize = 11.sp,
                                fontWeight = if (isSelected) FontWeight.Bold else FontWeight.Medium
                            )
                        }
                    }
                }
            }
        }

        // Metric Selector Row (Horizontal Scroll)
        item {
            LazyRow(
                horizontalArrangement = Arrangement.spacedBy(10.dp),
                modifier = Modifier.fillMaxWidth()
            ) {
                items(MetricType.entries) { metric ->
                    val isSelected = metric == selectedMetric
                    val activeBg = if (isSelected) metric.primaryColor.copy(alpha = 0.18f) else SmartHomeColors.CardAlt
                    val activeBorder = if (isSelected) metric.primaryColor else SmartHomeColors.Stroke

                    Box(
                        Modifier
                            .clip(RoundedCornerShape(16.dp))
                            .background(activeBg)
                            .border(1.5.dp, activeBorder, RoundedCornerShape(16.dp))
                            .clickable { selectedMetric = metric }
                            .padding(horizontal = 16.dp, vertical = 12.dp)
                    ) {
                        Row(
                            verticalAlignment = Alignment.CenterVertically,
                            horizontalArrangement = Arrangement.spacedBy(10.dp)
                        ) {
                            Box(
                                Modifier
                                    .size(10.dp)
                                    .clip(CircleShape)
                                    .background(metric.primaryColor)
                            )
                            Column {
                                Text(
                                    tr(metric.titleVi, metric.titleEn),
                                    color = if (isSelected) SmartHomeColors.TextPrimary else SmartHomeColors.TextSecondary,
                                    fontSize = 12.sp,
                                    fontWeight = if (isSelected) FontWeight.Bold else FontWeight.Medium
                                )
                                Text(
                                    "${formatValue(getMetricCurrent(metric, latestTelemetry))} ${metric.unit}",
                                    color = metric.primaryColor,
                                    fontSize = 14.sp,
                                    fontWeight = FontWeight.Bold,
                                    fontFamily = FontFamily.Monospace
                                )
                            }
                        }
                    }
                }
            }
        }

        // Main Visualizer Double-Bezel Card (Line / Area Gradient Chart)
        item {
            Box(
                Modifier
                    .fillMaxWidth()
                    .clip(RoundedCornerShape(24.dp))
                    .background(SmartHomeColors.BackgroundSoft)
                    .border(1.dp, SmartHomeColors.Stroke, RoundedCornerShape(24.dp))
                    .padding(8.dp)
            ) {
                Box(
                    Modifier
                        .fillMaxWidth()
                        .clip(RoundedCornerShape(18.dp))
                        .background(SmartHomeColors.Card)
                        .border(1.dp, SmartHomeColors.Stroke.copy(alpha = 0.6f), RoundedCornerShape(18.dp))
                        .padding(18.dp)
                ) {
                    Column(verticalArrangement = Arrangement.spacedBy(14.dp)) {
                        Row(
                            Modifier.fillMaxWidth(),
                            horizontalArrangement = Arrangement.SpaceBetween,
                            verticalAlignment = Alignment.CenterVertically
                        ) {
                            Row(verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                                Box(
                                    Modifier
                                        .size(12.dp)
                                        .clip(CircleShape)
                                        .background(selectedMetric.primaryColor)
                                )
                                Text(
                                    "${tr(selectedMetric.titleVi, selectedMetric.titleEn)} (${selectedMetric.unit})",
                                    color = SmartHomeColors.TextPrimary,
                                    fontSize = 16.sp,
                                    fontWeight = FontWeight.Bold
                                )
                            }

                            // Current Telemetry Value Pill
                            Box(
                                Modifier
                                    .clip(RoundedCornerShape(12.dp))
                                    .background(selectedMetric.primaryColor.copy(alpha = 0.15f))
                                    .border(1.dp, selectedMetric.primaryColor.copy(alpha = 0.4f), RoundedCornerShape(12.dp))
                                    .padding(horizontal = 14.dp, vertical = 6.dp)
                            ) {
                                Text(
                                    "${tr("Hiện tại: ", "Live: ")}${formatValue(currentVal)} ${selectedMetric.unit}",
                                    color = selectedMetric.primaryColor,
                                    fontSize = 13.sp,
                                    fontWeight = FontWeight.Bold,
                                    fontFamily = FontFamily.Monospace
                                )
                            }
                        }

                        // High-End Custom Bezier Area Chart Canvas
                        BezierAreaChartCanvas(
                            data = chartData,
                            metric = selectedMetric,
                            period = selectedPeriod,
                            hoveredIndex = hoveredIndex,
                            onHoverIndex = { hoveredIndex = it },
                            modifier = Modifier
                                .fillMaxWidth()
                                .height(220.dp)
                        )

                        // Chart Summary Legend & Range
                        Row(
                            Modifier.fillMaxWidth(),
                            horizontalArrangement = Arrangement.SpaceBetween,
                            verticalAlignment = Alignment.CenterVertically
                        ) {
                            Text(
                                "${tr("Khoảng tối ưu: ", "Normal range: ")}${selectedMetric.normalRange}",
                                color = SmartHomeColors.TextSecondary,
                                fontSize = 11.sp
                            )
                            Text(
                                tr("Chạm vào biểu đồ để kiểm tra chi tiết", "Touch chart points to inspect values"),
                                color = SmartHomeColors.TextMuted,
                                fontSize = 11.sp
                            )
                        }
                    }
                }
            }
        }

        // Summary Stats Grid (Min, Max, Avg, Quality status)
        item {
            Row(
                Modifier.fillMaxWidth(),
                horizontalArrangement = Arrangement.spacedBy(12.dp)
            ) {
                // Min Stat Card
                StatMetricCard(
                    modifier = Modifier.weight(1f),
                    title = tr("Thấp nhất (Min)", "Minimum"),
                    value = "${formatValue(minVal)} ${selectedMetric.unit}",
                    accent = SmartHomeColors.Info
                )
                // Max Stat Card
                StatMetricCard(
                    modifier = Modifier.weight(1f),
                    title = tr("Cao nhất (Max)", "Maximum"),
                    value = "${formatValue(maxVal)} ${selectedMetric.unit}",
                    accent = SmartHomeColors.Danger
                )
                // Avg Stat Card
                StatMetricCard(
                    modifier = Modifier.weight(1f),
                    title = tr("Trung bình (Avg)", "Average"),
                    value = "${formatValue(avgVal)} ${selectedMetric.unit}",
                    accent = SmartHomeColors.Success
                )
            }
        }

        // Dual Telemetry Gauges & Activity Bar Chart Row
        item {
            Row(
                Modifier.fillMaxWidth(),
                horizontalArrangement = Arrangement.spacedBy(14.dp)
            ) {
                // Gauge Card: Real-time AQI & Air Health index
                Box(
                    Modifier
                        .weight(1.1f)
                        .clip(RoundedCornerShape(20.dp))
                        .background(SmartHomeColors.Card)
                        .border(1.dp, SmartHomeColors.Stroke, RoundedCornerShape(20.dp))
                        .padding(16.dp)
                ) {
                    Column(
                        horizontalAlignment = Alignment.CenterHorizontally,
                        verticalArrangement = Arrangement.spacedBy(10.dp),
                        modifier = Modifier.fillMaxWidth()
                    ) {
                        Text(
                            tr("CHỈ SỐ KHÔNG KHÍ TỔNG HỢP (AQI)", "AIR QUALITY COMPOSITE (AQI)"),
                            color = SmartHomeColors.TextSecondary,
                            fontSize = 11.sp,
                            fontWeight = FontWeight.Bold,
                            letterSpacing = 0.5.sp
                        )

                        val aqiVal = (latestTelemetry?.metrics?.get("air_quality")?.value
                            ?: latestTelemetry?.metrics?.get("aqi")?.value
                            ?: 35.0).toInt()
                        RadialGaugeMeter(
                            value = aqiVal.toFloat(),
                            maxValue = 150f,
                            accentColor = if (aqiVal < 50) SmartHomeColors.Success else if (aqiVal < 100) SmartHomeColors.Warning else SmartHomeColors.Danger,
                            label = if (aqiVal < 50) tr("Trong lành", "Clean") else tr("Chú ý", "Moderate"),
                            unit = "AQI",
                            modifier = Modifier.size(150.dp)
                        )

                        Text(
                            tr("Hệ thống lọc & thông gió hoạt động bình thường", "Ventilation & purification nominal"),
                            color = SmartHomeColors.TextSecondary,
                            fontSize = 11.sp
                        )
                    }
                }

                // Bar Chart Card: Hourly Node & Power Distribution
                Box(
                    Modifier
                        .weight(1.3f)
                        .clip(RoundedCornerShape(20.dp))
                        .background(SmartHomeColors.Card)
                        .border(1.dp, SmartHomeColors.Stroke, RoundedCornerShape(20.dp))
                        .padding(16.dp)
                ) {
                    Column(
                        verticalArrangement = Arrangement.spacedBy(12.dp),
                        modifier = Modifier.fillMaxWidth()
                    ) {
                        Row(
                            Modifier.fillMaxWidth(),
                            horizontalArrangement = Arrangement.SpaceBetween,
                            verticalAlignment = Alignment.CenterVertically
                        ) {
                            Text(
                                tr("TIÊU THỤ NĂNG LƯỢNG THEO KHU VỰC", "ENERGY USAGE BY ZONE"),
                                color = SmartHomeColors.TextSecondary,
                                fontSize = 11.sp,
                                fontWeight = FontWeight.Bold,
                                letterSpacing = 0.5.sp
                            )
                            Text(
                                "Tổng: 4.8 kWh",
                                color = SmartHomeColors.Accent,
                                fontSize = 12.sp,
                                fontWeight = FontWeight.Bold,
                                fontFamily = FontFamily.Monospace
                            )
                        }

                        ZoneEnergyBarChart(
                            modifier = Modifier
                                .fillMaxWidth()
                                .height(130.dp)
                        )
                    }
                }
            }
        }
    }
}

@Composable
private fun StatMetricCard(
    modifier: Modifier,
    title: String,
    value: String,
    accent: Color
) {
    Box(
        modifier
            .clip(RoundedCornerShape(16.dp))
            .background(SmartHomeColors.Card)
            .border(1.dp, SmartHomeColors.Stroke, RoundedCornerShape(16.dp))
            .padding(14.dp)
    ) {
        Column(verticalArrangement = Arrangement.spacedBy(6.dp)) {
            Text(title, color = SmartHomeColors.TextSecondary, fontSize = 11.sp, fontWeight = FontWeight.Medium)
            Text(value, color = accent, fontSize = 16.sp, fontWeight = FontWeight.Bold, fontFamily = FontFamily.Monospace)
        }
    }
}

@Composable
private fun BezierAreaChartCanvas(
    data: List<Float>,
    metric: MetricType,
    period: TimePeriod,
    hoveredIndex: Int?,
    onHoverIndex: (Int?) -> Unit,
    modifier: Modifier = Modifier
) {
    if (data.isEmpty()) return

    val minVal = data.minOrNull() ?: 0f
    val maxVal = data.maxOrNull() ?: 100f
    val range = (maxVal - minVal).coerceAtLeast(0.01f)

    Canvas(
        modifier = modifier
            .pointerInput(data) {
                detectTapGestures { offset ->
                    val segmentWidth = size.width / (data.size - 1).coerceAtLeast(1)
                    val idx = (offset.x / segmentWidth).toInt().coerceIn(0, data.size - 1)
                    onHoverIndex(idx)
                }
            }
    ) {
        val width = size.width
        val height = size.height
        val paddingBottom = 28f
        val paddingTop = 16f
        val chartHeight = height - paddingBottom - paddingTop

        // Draw horizontal grid guide lines (3 dashed lines)
        val gridLines = 4
        for (i in 0..gridLines) {
            val y = paddingTop + (chartHeight * (i.toFloat() / gridLines))
            drawLine(
                color = Color.White.copy(alpha = 0.08f),
                start = Offset(0f, y),
                end = Offset(width, y),
                strokeWidth = 1f
            )
        }

        // Compute point offsets
        val points = data.mapIndexed { index, value ->
            val x = (index.toFloat() / (data.size - 1).coerceAtLeast(1)) * width
            val normalizedY = 1f - ((value - minVal) / range)
            val y = paddingTop + (normalizedY * chartHeight)
            Offset(x, y)
        }

        // Build smooth Cubic Bezier Path
        val strokePath = Path().apply {
            if (points.isNotEmpty()) {
                moveTo(points.first().x, points.first().y)
                for (i in 0 until points.size - 1) {
                    val p0 = points[i]
                    val p1 = points[i + 1]
                    val controlX = (p0.x + p1.x) / 2f
                    cubicTo(controlX, p0.y, controlX, p1.y, p1.x, p1.y)
                }
            }
        }

        // Build gradient filled area path
        val fillPath = Path().apply {
            addPath(strokePath)
            lineTo(width, height - paddingBottom)
            lineTo(0f, height - paddingBottom)
            close()
        }

        // Fill area with subtle gradient
        val areaBrush = Brush.verticalGradient(
            colors = listOf(
                metric.primaryColor.copy(alpha = 0.35f),
                metric.primaryColor.copy(alpha = 0.03f)
            ),
            startY = paddingTop,
            endY = height - paddingBottom
        )
        drawPath(fillPath, brush = areaBrush)

        // Draw line stroke with glow
        drawPath(
            path = strokePath,
            color = metric.primaryColor,
            style = Stroke(width = 3.dp.toPx(), cap = StrokeCap.Round, join = StrokeJoin.Round)
        )

        // Draw dots and inspection circles
        points.forEachIndexed { index, pt ->
            val isHovered = hoveredIndex == index
            if (isHovered) {
                // Glow halo
                drawCircle(
                    color = metric.primaryColor.copy(alpha = 0.3f),
                    radius = 12.dp.toPx(),
                    center = pt
                )
                drawCircle(
                    color = Color.White,
                    radius = 5.dp.toPx(),
                    center = pt
                )
                drawCircle(
                    color = metric.primaryColor,
                    radius = 3.5.dp.toPx(),
                    center = pt
                )
            } else if (index == points.size - 1 || index == 0 || index % 3 == 0) {
                drawCircle(
                    color = metric.primaryColor,
                    radius = 2.5.dp.toPx(),
                    center = pt
                )
            }
        }
    }
}

@Composable
private fun RadialGaugeMeter(
    value: Float,
    maxValue: Float,
    accentColor: Color,
    label: String,
    unit: String,
    modifier: Modifier
) {
    Box(modifier, contentAlignment = Alignment.Center) {
        Canvas(Modifier.matchParentSize()) {
            val strokeW = 12.dp.toPx()
            val startAngle = 140f
            val sweepTotal = 260f
            val arcSize = Size(size.width - strokeW, size.height - strokeW)
            val topLeft = Offset(strokeW / 2, strokeW / 2)

            // Background track
            drawArc(
                color = Color.White.copy(alpha = 0.08f),
                startAngle = startAngle,
                sweepAngle = sweepTotal,
                useCenter = false,
                topLeft = topLeft,
                size = arcSize,
                style = Stroke(width = strokeW, cap = StrokeCap.Round)
            )

            // Value arc
            val progress = (value / maxValue).coerceIn(0f, 1f)
            drawArc(
                color = accentColor,
                startAngle = startAngle,
                sweepAngle = sweepTotal * progress,
                useCenter = false,
                topLeft = topLeft,
                size = arcSize,
                style = Stroke(width = strokeW, cap = StrokeCap.Round)
            )
        }

        Column(horizontalAlignment = Alignment.CenterHorizontally) {
            Text(
                "${value.toInt()}",
                color = SmartHomeColors.TextPrimary,
                fontSize = 28.sp,
                fontWeight = FontWeight.Bold,
                fontFamily = FontFamily.Monospace
            )
            Text(
                unit,
                color = SmartHomeColors.TextSecondary,
                fontSize = 11.sp,
                fontWeight = FontWeight.Medium
            )
            Box(
                Modifier
                    .clip(RoundedCornerShape(8.dp))
                    .background(accentColor.copy(alpha = 0.15f))
                    .padding(horizontal = 8.dp, vertical = 2.dp)
            ) {
                Text(label, color = accentColor, fontSize = 10.sp, fontWeight = FontWeight.Bold)
            }
        }
    }
}

@Composable
private fun ZoneEnergyBarChart(modifier: Modifier) {
    val zones = listOf(
        Pair("Phòng Khách", 1.8f),
        Pair("Phòng Ngủ", 1.2f),
        Pair("Bếp & Ăn", 0.9f),
        Pair("Cổng An Ninh", 0.5f),
        Pair("Ban Công", 0.4f)
    )
    val maxVal = 2.0f

    Column(modifier, verticalArrangement = Arrangement.spacedBy(8.dp)) {
        zones.forEach { (name, energy) ->
            Row(
                Modifier.fillMaxWidth(),
                verticalAlignment = Alignment.CenterVertically,
                horizontalArrangement = Arrangement.spacedBy(10.dp)
            ) {
                Text(
                    name,
                    color = SmartHomeColors.TextSecondary,
                    fontSize = 11.sp,
                    modifier = Modifier.width(90.dp)
                )
                Box(
                    Modifier
                        .weight(1f)
                        .height(10.dp)
                        .clip(RoundedCornerShape(5.dp))
                        .background(Color.White.copy(alpha = 0.08f))
                ) {
                    Box(
                        Modifier
                            .fillMaxHeight()
                            .fillMaxWidth(fraction = energy / maxVal)
                            .clip(RoundedCornerShape(5.dp))
                            .background(
                                Brush.horizontalGradient(
                                    listOf(SmartHomeColors.Accent, SmartHomeColors.Success)
                                )
                            )
                    )
                }
                Text(
                    "$energy kWh",
                    color = SmartHomeColors.TextPrimary,
                    fontSize = 11.sp,
                    fontWeight = FontWeight.Bold,
                    fontFamily = FontFamily.Monospace,
                    modifier = Modifier.width(55.dp)
                )
            }
        }
    }
}

private fun getMetricCurrent(metric: MetricType, telemetry: TelemetryReading?): Float {
    if (telemetry == null) {
        return when (metric) {
            MetricType.TEMPERATURE -> 26.5f
            MetricType.HUMIDITY -> 58.0f
            MetricType.CO_GAS -> 4.2f
            MetricType.PM25 -> 14.5f
            MetricType.PRESSURE -> 1013.2f
            MetricType.AQI -> 32.0f
            MetricType.ENERGY -> 2.4f
        }
    }
    val metrics = telemetry.metrics
    return when (metric) {
        MetricType.TEMPERATURE -> (metrics["temperature"]?.value ?: metrics["temp"]?.value ?: 26.5).toFloat()
        MetricType.HUMIDITY -> (metrics["humidity"]?.value ?: 58.0).toFloat()
        MetricType.CO_GAS -> (metrics["co_gas"]?.value ?: metrics["co_ppm"]?.value ?: 4.2).toFloat()
        MetricType.PM25 -> (metrics["dust_pm25"]?.value ?: metrics["pm25"]?.value ?: 14.5).toFloat()
        MetricType.PRESSURE -> (metrics["pressure"]?.value ?: metrics["pressure_hpa"]?.value ?: 1013.2).toFloat()
        MetricType.AQI -> (metrics["air_quality"]?.value ?: metrics["aqi"]?.value ?: 32.0).toFloat()
        MetricType.ENERGY -> (metrics["energy"]?.value ?: 2.4).toFloat()
    }
}

private fun generateTelemetryHistory(metric: MetricType, period: TimePeriod, telemetry: TelemetryReading?): List<Float> {
    val base = getMetricCurrent(metric, telemetry)
    val pointsCount = when (period) {
        TimePeriod.REALTIME -> 12
        TimePeriod.HOURS_24 -> 24
        TimePeriod.DAYS_7 -> 14
        TimePeriod.DAYS_30 -> 30
    }

    return (0 until pointsCount).map { i ->
        val variance = sin(i * 0.45f) * (base * 0.08f) + cos(i * 0.8f) * (base * 0.04f)
        (base + variance).coerceAtLeast(0f)
    }
}

private fun formatValue(value: Float): String {
    return String.format(java.util.Locale.US, "%.1f", value)
}
