import 'dart:math';
import 'package:flutter/material.dart';
import 'package:google_fonts/google_fonts.dart';
import 'package:provider/provider.dart';
import '../models/bms_models.dart';
import '../providers/bms_provider.dart';
import '../providers/theme_provider.dart';
import '../theme/app_theme.dart';
import '../widgets/common_widgets.dart';
import 'ai_prediction_screen.dart';
import 'alerts_screen.dart';
import 'analytics_screen.dart';
import 'battery_details_screen.dart';
import 'history_screen.dart';
import 'settings_screen.dart';

class DashboardScreen extends StatefulWidget {
  const DashboardScreen({super.key});

  @override
  State<DashboardScreen> createState() => _DashboardScreenState();
}

class _DashboardScreenState extends State<DashboardScreen>
    with SingleTickerProviderStateMixin {
  int _selectedIndex = 0;
  late AnimationController _rotateController;

  final List<Widget> _screens = const [
    _DashboardHome(),
    AnalyticsScreen(),
    AlertsScreen(),
    SettingsScreen(),
  ];

  @override
  void initState() {
    super.initState();
    _rotateController = AnimationController(
      vsync: this,
      duration: const Duration(seconds: 4),
    )..repeat();
  }

  @override
  void dispose() {
    _rotateController.dispose();
    super.dispose();
  }

  @override
  Widget build(BuildContext context) {
    final isDark = Theme.of(context).brightness == Brightness.dark;
    return Scaffold(
      body: _screens[_selectedIndex],
      bottomNavigationBar: Container(
        decoration: BoxDecoration(
          color: isDark ? AppTheme.cardDark : Colors.white,
          boxShadow: [
            BoxShadow(
              color: Colors.black.withOpacity(0.08),
              blurRadius: 20,
              offset: const Offset(0, -4),
            ),
          ],
        ),
        child: SafeArea(
          child: Padding(
            padding: const EdgeInsets.symmetric(horizontal: 8, vertical: 8),
            child: Row(
              mainAxisAlignment: MainAxisAlignment.spaceAround,
              children: [
                _NavItem(
                    icon: Icons.dashboard_rounded,
                    label: 'Home',
                    selected: _selectedIndex == 0,
                    onTap: () => setState(() => _selectedIndex = 0)),
                _NavItem(
                    icon: Icons.bar_chart_rounded,
                    label: 'Analytics',
                    selected: _selectedIndex == 1,
                    onTap: () => setState(() => _selectedIndex = 1)),
                _NavItem(
                    icon: Icons.notifications_outlined,
                    label: 'Alerts',
                    selected: _selectedIndex == 2,
                    onTap: () => setState(() => _selectedIndex = 2)),
                _NavItem(
                    icon: Icons.settings_outlined,
                    label: 'Settings',
                    selected: _selectedIndex == 3,
                    onTap: () => setState(() => _selectedIndex = 3)),
              ],
            ),
          ),
        ),
      ),
    );
  }
}

class _NavItem extends StatelessWidget {
  final IconData icon;
  final String label;
  final bool selected;
  final VoidCallback onTap;

  const _NavItem({
    required this.icon,
    required this.label,
    required this.selected,
    required this.onTap,
  });

  @override
  Widget build(BuildContext context) {
    final color = selected ? AppTheme.primaryGreen : Colors.grey;
    return GestureDetector(
      onTap: onTap,
      child: AnimatedContainer(
        duration: const Duration(milliseconds: 200),
        padding: const EdgeInsets.symmetric(horizontal: 16, vertical: 8),
        decoration: BoxDecoration(
          color: selected ? AppTheme.primaryGreen.withOpacity(0.1) : null,
          borderRadius: BorderRadius.circular(12),
        ),
        child: Column(
          mainAxisSize: MainAxisSize.min,
          children: [
            Icon(icon, color: color, size: 24),
            const SizedBox(height: 2),
            Text(
              label,
              style: GoogleFonts.inter(
                fontSize: 11,
                fontWeight: selected ? FontWeight.w700 : FontWeight.w400,
                color: color,
              ),
            ),
          ],
        ),
      ),
    );
  }
}

// ─── Dashboard Home Content ───────────────────────────────────────────────────
class _DashboardHome extends StatelessWidget {
  const _DashboardHome();

  @override
  Widget build(BuildContext context) {
    final isDark = Theme.of(context).brightness == Brightness.dark;
    final themeProvider = Provider.of<ThemeProvider>(context);
    final bms = context.watch<BmsProvider>();
    final device = bms.device;
    final recentAlerts = bms.alerts.take(3).toList();
    final textColor = isDark ? Colors.white : AppTheme.textPrimaryLight;

    return SafeArea(
      child: SingleChildScrollView(
        padding: const EdgeInsets.all(20),
        child: Column(
          crossAxisAlignment: CrossAxisAlignment.start,
          children: [
            // App Bar
            Row(
              mainAxisAlignment: MainAxisAlignment.spaceBetween,
              children: [
                Column(
                  crossAxisAlignment: CrossAxisAlignment.start,
                  children: [
                    Text(
                      bms.isDemoMode
                          ? 'Demo Mode • ${device.deviceId}'
                          : 'Live Firestore • ${device.deviceId}',
                      style: GoogleFonts.inter(
                        fontSize: 12,
                        fontWeight: FontWeight.w600,
                        color: bms.isDemoMode
                            ? AppTheme.warningOrange
                            : AppTheme.primaryGreen,
                      ),
                    ),
                    Text('BMS Dashboard',
                        style: GoogleFonts.inter(
                            fontSize: 22,
                            fontWeight: FontWeight.w800,
                            color: textColor)),
                  ],
                ),
                Row(
                  children: [
                    IconButton(
                      icon: Icon(
                          isDark
                              ? Icons.light_mode_outlined
                              : Icons.dark_mode_outlined,
                          color: textColor),
                      onPressed: () => themeProvider.toggleTheme(),
                    ),
                    const SizedBox(width: 4),
                    CircleAvatar(
                      radius: 20,
                      backgroundColor: AppTheme.primaryGreen.withOpacity(0.15),
                      child: const Icon(Icons.person_outline,
                          color: AppTheme.primaryGreen, size: 20),
                    ),
                  ],
                ),
              ],
            ),
            const SizedBox(height: 24),

            // Large Battery Status Card
            _BatteryStatusCard(device: device),
            const SizedBox(height: 20),

            // Stats Grid
            GridView.count(
              crossAxisCount: 2,
              shrinkWrap: true,
              physics: const NeverScrollableScrollPhysics(),
              mainAxisSpacing: 12,
              crossAxisSpacing: 12,
              childAspectRatio: 1.3,
              children: [
                StatCard(
                    label: 'Pack Voltage',
                    value: device.packVoltageV.toStringAsFixed(2),
                    unit: 'V',
                    icon: Icons.electric_bolt,
                    iconColor: AppTheme.electricBlue),
                StatCard(
                    label: 'Current',
                    value: device.currentA.toStringAsFixed(2),
                    unit: 'A',
                    icon: Icons.compress_rounded,
                    iconColor: AppTheme.primaryGreen),
                StatCard(
                    label: 'Power',
                    value: device.powerW.toStringAsFixed(1),
                    unit: 'W',
                    icon: Icons.power_rounded,
                    iconColor: AppTheme.warningOrange),
                StatCard(
                    label: 'Temperature',
                    value: device.avgTempC.toStringAsFixed(1),
                    unit: '°C',
                    icon: Icons.thermostat_rounded,
                    iconColor: AppTheme.criticalRed),
              ],
            ),
            const SizedBox(height: 20),

            // Quick Actions
            const SectionHeader(title: 'Quick Actions'),
            const SizedBox(height: 14),
            _QuickActions(),
            const SizedBox(height: 20),

            // UPS & Charging Status
            Row(
              children: [
                Expanded(
                  child: BmsCard(
                    padding: const EdgeInsets.all(16),
                    child: Row(
                      children: [
                        Container(
                          width: 40,
                          height: 40,
                          decoration: BoxDecoration(
                            color: AppTheme.primaryGreen.withOpacity(0.12),
                            borderRadius: BorderRadius.circular(10),
                          ),
                          child: const Icon(Icons.bolt,
                              color: AppTheme.primaryGreen),
                        ),
                        const SizedBox(width: 10),
                        Expanded(
                          child: Column(
                            crossAxisAlignment: CrossAxisAlignment.start,
                            children: [
                              Text('State',
                                  style: GoogleFonts.inter(
                                      fontSize: 12,
                                      color: AppTheme.textSecondaryLight)),
                              Text(
                                  device.chargingState[0].toUpperCase() +
                                      device.chargingState.substring(1),
                                  maxLines: 1,
                                  overflow: TextOverflow.ellipsis,
                                  style: GoogleFonts.inter(
                                      fontSize: 15,
                                      fontWeight: FontWeight.w700,
                                      color: AppTheme.primaryGreen)),
                            ],
                          ),
                        ),
                      ],
                    ),
                  ),
                ),
                const SizedBox(width: 12),
                Expanded(
                  child: BmsCard(
                    padding: const EdgeInsets.all(16),
                    child: Row(
                      children: [
                        Container(
                          width: 40,
                          height: 40,
                          decoration: BoxDecoration(
                            color: AppTheme.electricBlue.withOpacity(0.12),
                            borderRadius: BorderRadius.circular(10),
                          ),
                          child: const Icon(Icons.backup_outlined,
                              color: AppTheme.electricBlue),
                        ),
                        const SizedBox(width: 10),
                        Expanded(
                          child: Column(
                            crossAxisAlignment: CrossAxisAlignment.start,
                            children: [
                              Text('UPS Status',
                                  style: GoogleFonts.inter(
                                      fontSize: 12,
                                      color: AppTheme.textSecondaryLight)),
                              Text(
                                  device.upsStatus == 'on_battery'
                                      ? 'On Battery'
                                      : (device.isOnline ? 'Online' : 'Offline'),
                                  maxLines: 1,
                                  overflow: TextOverflow.ellipsis,
                                  style: GoogleFonts.inter(
                                      fontSize: 15,
                                      fontWeight: FontWeight.w700,
                                      color: device.isOnline
                                          ? AppTheme.electricBlue
                                          : AppTheme.criticalRed)),
                            ],
                          ),
                        ),
                      ],
                    ),
                  ),
                ),
              ],
            ),
            const SizedBox(height: 20),

            // Recent Alerts
            SectionHeader(
              title: 'Recent Alerts',
              action: 'See All',
              onActionTap: () => Navigator.push(context,
                  MaterialPageRoute(builder: (_) => const AlertsScreen())),
            ),
            const SizedBox(height: 14),
            if (recentAlerts.isEmpty)
              const AlertTile(
                title: 'All Clear',
                description: 'No active BMS warnings or faults.',
                time: 'Now',
                severity: AlertSeverity.success,
                resolved: true,
              )
            else
              ...recentAlerts.map((a) => AlertTile(
                    title: a.title,
                    description: a.description,
                    time: formatRelativeTime(a.createdAt),
                    severity: a.severity,
                    resolved: a.resolved,
                  )),
            const SizedBox(height: 20),
          ],
        ),
      ),
    );
  }
}

// ─── Battery Status Card ─────────────────────────────────────────────────────
class _BatteryStatusCard extends StatelessWidget {
  final BmsDevice device;
  const _BatteryStatusCard({required this.device});

  @override
  Widget build(BuildContext context) {
    final socProgress = (device.socPct / 100.0).clamp(0.0, 1.0);
    return Container(
      padding: const EdgeInsets.all(24),
      decoration: BoxDecoration(
        gradient: const LinearGradient(
          begin: Alignment.topLeft,
          end: Alignment.bottomRight,
          colors: [Color(0xFF003D1F), Color(0xFF00611F), Color(0xFF001A40)],
        ),
        borderRadius: BorderRadius.circular(24),
        boxShadow: [
          BoxShadow(
            color: AppTheme.primaryGreen.withOpacity(0.25),
            blurRadius: 24,
            offset: const Offset(0, 8),
          ),
        ],
      ),
      child: Column(
        children: [
          Row(
            crossAxisAlignment: CrossAxisAlignment.start,
            children: [
              Expanded(
                child: Column(
                  crossAxisAlignment: CrossAxisAlignment.start,
                  children: [
                    Container(
                      padding: const EdgeInsets.symmetric(
                          horizontal: 10, vertical: 4),
                      decoration: BoxDecoration(
                        color: (device.isOnline
                                ? AppTheme.primaryGreen
                                : AppTheme.criticalRed)
                            .withOpacity(0.2),
                        borderRadius: BorderRadius.circular(20),
                      ),
                      child: Row(
                        mainAxisSize: MainAxisSize.min,
                        children: [
                          Container(
                            width: 6,
                            height: 6,
                            decoration: BoxDecoration(
                              color: device.isOnline
                                  ? AppTheme.primaryGreen
                                  : AppTheme.criticalRed,
                              shape: BoxShape.circle,
                            ),
                          ),
                          const SizedBox(width: 6),
                          Text(device.isOnline ? 'Online' : 'Offline',
                              style: GoogleFonts.inter(
                                  fontSize: 12,
                                  fontWeight: FontWeight.w600,
                                  color: device.isOnline
                                      ? AppTheme.primaryGreen
                                      : AppTheme.criticalRed)),
                        ],
                      ),
                    ),
                    const SizedBox(height: 16),
                    Text('Battery Health',
                        style: GoogleFonts.inter(
                            fontSize: 13,
                            color: Colors.white.withOpacity(0.6))),
                    const SizedBox(height: 4),
                    Text(device.healthLabel,
                        style: GoogleFonts.inter(
                            fontSize: 24,
                            fontWeight: FontWeight.w800,
                            color: AppTheme.primaryGreen)),
                    const SizedBox(height: 20),
                    _InfoRow('SOC', '${device.socPct.toStringAsFixed(1)}%',
                        Colors.white),
                    const SizedBox(height: 8),
                    _InfoRow('SOH', '${device.sohPct.toStringAsFixed(1)}%',
                        AppTheme.primaryGreen),
                    const SizedBox(height: 8),
                    _InfoRow('RUL', '${device.rulCycles.round()} cycles',
                        AppTheme.electricBlue),
                  ],
                ),
              ),
              const SizedBox(width: 20),
              TweenAnimationBuilder<double>(
                tween: Tween<double>(begin: 0, end: socProgress),
                duration: const Duration(milliseconds: 900),
                curve: Curves.easeOutCubic,
                builder: (_, value, __) => _CircularBattery(
                  progress: value,
                  percentage: (value * 100).round(),
                ),
              ),
            ],
          ),
        ],
      ),
    );
  }
}

class _InfoRow extends StatelessWidget {
  final String label;
  final String value;
  final Color valueColor;

  const _InfoRow(this.label, this.value, this.valueColor);

  @override
  Widget build(BuildContext context) {
    return Row(
      children: [
        Text('$label  ',
            style: GoogleFonts.inter(
                fontSize: 13, color: Colors.white.withOpacity(0.5))),
        Text(value,
            style: GoogleFonts.inter(
                fontSize: 14,
                fontWeight: FontWeight.w700,
                color: valueColor)),
      ],
    );
  }
}

class _CircularBattery extends StatelessWidget {
  final double progress;
  final int percentage;

  const _CircularBattery({required this.progress, required this.percentage});

  @override
  Widget build(BuildContext context) {
    return SizedBox(
      width: 130,
      height: 130,
      child: CustomPaint(
        painter: _CircularPainter(progress: progress),
        child: Center(
          child: Column(
            mainAxisAlignment: MainAxisAlignment.center,
            children: [
              Text(
                '$percentage%',
                style: GoogleFonts.inter(
                  fontSize: 28,
                  fontWeight: FontWeight.w900,
                  color: Colors.white,
                ),
              ),
              Text(
                'SOC',
                style: GoogleFonts.inter(
                  fontSize: 11,
                  color: Colors.white.withOpacity(0.5),
                ),
              ),
            ],
          ),
        ),
      ),
    );
  }
}

class _CircularPainter extends CustomPainter {
  final double progress;
  _CircularPainter({required this.progress});

  @override
  void paint(Canvas canvas, Size size) {
    final center = Offset(size.width / 2, size.height / 2);
    final radius = size.width / 2 - 8;

    // Background arc
    final bgPaint = Paint()
      ..color = Colors.white.withOpacity(0.1)
      ..strokeWidth = 10
      ..style = PaintingStyle.stroke
      ..strokeCap = StrokeCap.round;
    canvas.drawCircle(center, radius, bgPaint);

    // Progress arc
    final progressPaint = Paint()
      ..shader = const SweepGradient(
        startAngle: -pi / 2,
        endAngle: 3 * pi / 2,
        colors: [Color(0xFF00C853), Color(0xFF00E676), Color(0xFF2979FF)],
      ).createShader(Rect.fromCircle(center: center, radius: radius))
      ..strokeWidth = 10
      ..style = PaintingStyle.stroke
      ..strokeCap = StrokeCap.round;
    canvas.drawArc(
      Rect.fromCircle(center: center, radius: radius),
      -pi / 2,
      2 * pi * progress,
      false,
      progressPaint,
    );

    // Glow
    final glowPaint = Paint()
      ..color = const Color(0xFF00C853).withOpacity(0.3)
      ..maskFilter = const MaskFilter.blur(BlurStyle.normal, 8)
      ..strokeWidth = 10
      ..style = PaintingStyle.stroke
      ..strokeCap = StrokeCap.round;
    canvas.drawArc(
      Rect.fromCircle(center: center, radius: radius),
      -pi / 2,
      2 * pi * progress,
      false,
      glowPaint,
    );
  }

  @override
  bool shouldRepaint(_CircularPainter old) => old.progress != progress;
}

// ─── Quick Actions ────────────────────────────────────────────────────────────
class _QuickActions extends StatelessWidget {
  @override
  Widget build(BuildContext context) {
    final actions = [
      (Icons.battery_full_rounded, 'Battery\nDetails', AppTheme.electricBlue,
          () => Navigator.push(
              context,
              MaterialPageRoute(
                  builder: (_) => const BatteryDetailsScreen()))),
      (Icons.psychology_outlined, 'AI\nAnalysis', AppTheme.primaryGreen,
          () => Navigator.push(
              context,
              MaterialPageRoute(
                  builder: (_) => const AIPredictionScreen()))),
      (Icons.history_rounded, 'History', AppTheme.warningOrange,
          () => Navigator.push(
              context,
              MaterialPageRoute(
                  builder: (_) => const HistoryScreen()))),
      (Icons.settings_outlined, 'Settings', Colors.grey,
          () => Navigator.push(
              context,
              MaterialPageRoute(builder: (_) => const SettingsScreen()))),
    ];

    return Row(
      mainAxisAlignment: MainAxisAlignment.spaceAround,
      children: actions
          .map((a) => _QuickActionItem(
                icon: a.$1,
                label: a.$2,
                color: a.$3,
                onTap: a.$4,
              ))
          .toList(),
    );
  }
}

class _QuickActionItem extends StatelessWidget {
  final IconData icon;
  final String label;
  final Color color;
  final VoidCallback onTap;

  const _QuickActionItem({
    required this.icon,
    required this.label,
    required this.color,
    required this.onTap,
  });

  @override
  Widget build(BuildContext context) {
    final isDark = Theme.of(context).brightness == Brightness.dark;
    return GestureDetector(
      onTap: onTap,
      child: Column(
        children: [
          Container(
            width: 60,
            height: 60,
            decoration: BoxDecoration(
              color: color.withOpacity(0.12),
              borderRadius: BorderRadius.circular(18),
              border: Border.all(color: color.withOpacity(0.25), width: 1.5),
            ),
            child: Icon(icon, color: color, size: 26),
          ),
          const SizedBox(height: 8),
          Text(
            label,
            textAlign: TextAlign.center,
            style: GoogleFonts.inter(
              fontSize: 11,
              fontWeight: FontWeight.w600,
              color:
                  isDark ? AppTheme.textSecondaryDark : AppTheme.textSecondaryLight,
            ),
          ),
        ],
      ),
    );
  }
}
