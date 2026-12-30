import 'package:cloud_firestore/cloud_firestore.dart';
import '../widgets/common_widgets.dart';

String formatRelativeTime(DateTime dt) {
  final diff = DateTime.now().difference(dt);
  if (diff.inSeconds < 60) return 'Just now';
  if (diff.inMinutes < 60) return '${diff.inMinutes}m ago';
  if (diff.inHours < 24) return '${diff.inHours}h ago';
  return '${diff.inDays}d ago';
}

double _toDouble(dynamic value, [double fallback = 0.0]) {
  if (value is num) return value.toDouble();
  if (value is String) return double.tryParse(value) ?? fallback;
  return fallback;
}

int _toInt(dynamic value, [int fallback = 0]) {
  if (value is int) return value;
  if (value is num) return value.toInt();
  if (value is String) return int.tryParse(value) ?? fallback;
  return fallback;
}

DateTime _toDateTime(dynamic value, [DateTime? fallback]) {
  if (value is Timestamp) return value.toDate();
  if (value is DateTime) return value;
  if (value is int) return DateTime.fromMillisecondsSinceEpoch(value);
  if (value is String) return DateTime.tryParse(value) ?? (fallback ?? DateTime.now());
  return fallback ?? DateTime.now();
}

/// Per-cell telemetry and Edge AI state (matches the 3S ESP32-S3 BMS firmware).
class BmsCell {
  final int id;
  final double voltageV;
  final double tempC;
  final double socPct;
  final double sohPct;
  final double rulCycles;
  final String status;

  const BmsCell({
    required this.id,
    required this.voltageV,
    required this.tempC,
    required this.socPct,
    required this.sohPct,
    required this.rulCycles,
    required this.status,
  });

  factory BmsCell.fromMap(Map<String, dynamic> map, {int fallbackId = 1}) {
    final voltage = _toDouble(map['voltageV']);
    final temp = _toDouble(map['tempC'], 25.0);
    final rawStatus = map['status'] as String?;
    return BmsCell(
      id: _toInt(map['id'], fallbackId),
      voltageV: voltage,
      tempC: temp,
      socPct: _toDouble(map['socPct']),
      sohPct: _toDouble(map['sohPct'], 100.0),
      rulCycles: _toDouble(map['rulCycles']),
      status: rawStatus ?? _deriveCellStatus(voltage, temp),
    );
  }

  static String _deriveCellStatus(double voltage, double temp) {
    if (temp >= 50.0 || voltage <= 3.0 || voltage >= 4.25) return 'Critical';
    if (temp >= 45.0 || voltage <= 3.2) return 'Warning';
    return 'Normal';
  }

  Map<String, dynamic> toMap() => {
        'id': id,
        'voltageV': voltageV,
        'tempC': tempC,
        'socPct': socPct,
        'sohPct': sohPct,
        'rulCycles': rulCycles,
        'status': status,
      };
}

/// Live snapshot document stored at `devices/{deviceId}`.
class BmsDevice {
  final String deviceId;
  final String name;
  final String chemistry;
  final double capacityAh;
  final String upsStatus; // "online" | "on_battery" | "offline"
  final String chargingState; // "charging" | "discharging" | "idle"
  final int cycleAge;
  final double packVoltageV;
  final double currentA;
  final double powerW;
  final double avgTempC;
  final double socPct;
  final double sohPct;
  final double rulCycles;
  final bool balancingActive;
  final List<BmsCell> cells;
  final DateTime updatedAt;

  const BmsDevice({
    required this.deviceId,
    required this.name,
    required this.chemistry,
    required this.capacityAh,
    required this.upsStatus,
    required this.chargingState,
    required this.cycleAge,
    required this.packVoltageV,
    required this.currentA,
    required this.powerW,
    required this.avgTempC,
    required this.socPct,
    required this.sohPct,
    required this.rulCycles,
    required this.balancingActive,
    required this.cells,
    required this.updatedAt,
  });

  bool get isOnline =>
      upsStatus.toLowerCase() != 'offline' &&
      DateTime.now().difference(updatedAt).inMinutes < 5;

  bool get isCharging => chargingState.toLowerCase() == 'charging';

  double get cellVoltageSpreadMv {
    if (cells.length < 2) return 0;
    final voltages = cells.map((c) => c.voltageV).toList()..sort();
    return (voltages.last - voltages.first) * 1000.0;
  }

  /// Approximate months of remaining life assuming ~1 cycle/day, or 0 if exhausted.
  int get estimatedMonthsLeft => (rulCycles / 30.0).round().clamp(0, 120);

  String get healthLabel {
    if (sohPct >= 90) return 'Excellent';
    if (sohPct >= 80) return 'Good';
    if (sohPct >= 70) return 'Fair';
    return 'Replace Soon';
  }

  factory BmsDevice.fromFirestore(DocumentSnapshot<Map<String, dynamic>> doc) {
    final data = doc.data() ?? <String, dynamic>{};
    final pack = (data['pack'] as Map<String, dynamic>?) ?? <String, dynamic>{};
    final rawCells = (data['cells'] as List<dynamic>?) ?? const [];

    final cells = <BmsCell>[];
    for (int i = 0; i < rawCells.length; i++) {
      final item = rawCells[i];
      if (item is Map<String, dynamic>) {
        cells.add(BmsCell.fromMap(item, fallbackId: i + 1));
      } else if (item is Map) {
        cells.add(BmsCell.fromMap(Map<String, dynamic>.from(item), fallbackId: i + 1));
      }
    }

    final voltageV = _toDouble(pack['voltageV'], _toDouble(data['packV']));
    final currentA = _toDouble(pack['currentA'], _toDouble(data['currentA']));
    final powerW = _toDouble(pack['powerW'], voltageV * currentA.abs());

    return BmsDevice(
      deviceId: doc.id,
      name: (data['name'] as String?) ?? 'UPS SmartBMS-01',
      chemistry: (data['chemistry'] as String?) ?? 'Li-ion 3S',
      capacityAh: _toDouble(data['capacityAh'], 2.2),
      upsStatus: (data['upsStatus'] as String?) ?? 'online',
      chargingState: (data['chargingState'] as String?) ??
          (currentA > 0.05
              ? 'charging'
              : currentA < -0.05
                  ? 'discharging'
                  : 'idle'),
      cycleAge: _toInt(data['cycleAge']),
      packVoltageV: voltageV,
      currentA: currentA,
      powerW: powerW,
      avgTempC: _toDouble(pack['avgTempC'], 25.0),
      socPct: _toDouble(pack['socPct']).clamp(0.0, 100.0),
      sohPct: _toDouble(pack['sohPct'], 100.0).clamp(0.0, 120.0),
      rulCycles: _toDouble(pack['rulCycles']).clamp(0.0, 5000.0),
      balancingActive: (data['balancingActive'] as bool?) ?? false,
      cells: cells,
      updatedAt: _toDateTime(data['updatedAt']),
    );
  }

  /// Realistic 3S demo snapshot matching the ESP32-S3 Edge AI BMS firmware.
  factory BmsDevice.demo({String deviceId = 'ups-bms-01'}) {
    return BmsDevice(
      deviceId: deviceId,
      name: 'UPS SmartBMS-01 (Demo)',
      chemistry: 'Li-ion 3S',
      capacityAh: 2.2,
      upsStatus: 'online',
      chargingState: 'discharging',
      cycleAge: 142,
      packVoltageV: 11.54,
      currentA: -1.45,
      powerW: 16.7,
      avgTempC: 31.2,
      socPct: 78.0,
      sohPct: 94.2,
      rulCycles: 410.0,
      balancingActive: true,
      cells: const [
        BmsCell(
          id: 1,
          voltageV: 3.85,
          tempC: 30.8,
          socPct: 78.4,
          sohPct: 94.6,
          rulCycles: 422,
          status: 'Normal',
        ),
        BmsCell(
          id: 2,
          voltageV: 3.83,
          tempC: 31.9,
          socPct: 77.2,
          sohPct: 93.4,
          rulCycles: 398,
          status: 'Warning',
        ),
        BmsCell(
          id: 3,
          voltageV: 3.86,
          tempC: 30.9,
          socPct: 78.5,
          sohPct: 94.5,
          rulCycles: 410,
          status: 'Normal',
        ),
      ],
      updatedAt: DateTime.now(),
    );
  }
}

/// Time-series point stored at `devices/{deviceId}/telemetry/{autoId}`.
class BmsTelemetryPoint {
  final double packV;
  final double currentA;
  final double powerW;
  final double avgTempC;
  final double socPct;
  final double sohPct;
  final List<double> cellV;
  final List<double> cellT;
  final DateTime timestamp;

  const BmsTelemetryPoint({
    required this.packV,
    required this.currentA,
    required this.powerW,
    required this.avgTempC,
    required this.socPct,
    required this.sohPct,
    required this.cellV,
    required this.cellT,
    required this.timestamp,
  });

  factory BmsTelemetryPoint.fromFirestore(
      DocumentSnapshot<Map<String, dynamic>> doc) {
    final data = doc.data() ?? <String, dynamic>{};
    final v = _toDouble(data['packV']);
    final i = _toDouble(data['currentA']);
    return BmsTelemetryPoint(
      packV: v,
      currentA: i,
      powerW: _toDouble(data['powerW'], v * i.abs()),
      avgTempC: _toDouble(data['avgTempC'], 25.0),
      socPct: _toDouble(data['socPct']),
      sohPct: _toDouble(data['sohPct'], 100.0),
      cellV: ((data['cellV'] as List<dynamic>?) ?? const [])
          .map((e) => _toDouble(e))
          .toList(),
      cellT: ((data['cellT'] as List<dynamic>?) ?? const [])
          .map((e) => _toDouble(e))
          .toList(),
      timestamp: _toDateTime(data['timestamp']),
    );
  }

  static List<BmsTelemetryPoint> demoSeries() {
    final now = DateTime.now();
    return List.generate(24, (idx) {
      final offsetHours = 23 - idx;
      final t = now.subtract(Duration(hours: offsetHours));
      final soc = (95.0 - idx * 0.72).clamp(20.0, 100.0);
      final v = 10.6 + (soc / 100.0) * 1.4;
      final current = -1.2 - (idx % 4) * 0.15;
      final temp = 28.5 + (idx % 6) * 0.8;
      return BmsTelemetryPoint(
        packV: v,
        currentA: current,
        powerW: (v * current.abs()),
        avgTempC: temp,
        socPct: soc,
        sohPct: 94.2,
        cellV: [v / 3, v / 3 - 0.01, v / 3 + 0.01],
        cellT: [temp - 0.3, temp + 0.5, temp - 0.2],
        timestamp: t,
      );
    });
  }
}

/// Completed cycle summary stored at `devices/{deviceId}/cycles/{autoId}`.
class BmsCycle {
  final String id;
  final int cycleAge;
  final String type; // "Charging" | "Discharging"
  final int durationS;
  final double minV;
  final double meanV;
  final double maxV;
  final double meanTempC;
  final double startSoc;
  final double endSoc;
  final double energyWh;
  final double sohPct;
  final double rulCycles;
  final DateTime endedAt;

  const BmsCycle({
    required this.id,
    required this.cycleAge,
    required this.type,
    required this.durationS,
    required this.minV,
    required this.meanV,
    required this.maxV,
    required this.meanTempC,
    required this.startSoc,
    required this.endSoc,
    required this.energyWh,
    required this.sohPct,
    required this.rulCycles,
    required this.endedAt,
  });

  DateTime get startedAt => endedAt.subtract(Duration(seconds: durationS));

  factory BmsCycle.fromFirestore(DocumentSnapshot<Map<String, dynamic>> doc) {
    final data = doc.data() ?? <String, dynamic>{};
    final cells = (data['cells'] as List<dynamic>?) ?? const [];
    double avgSoh = _toDouble(data['sohPct'], 95.0);
    double minRul = _toDouble(data['rulCycles'], 400.0);
    if (cells.isNotEmpty) {
      final sohVals = <double>[];
      final rulVals = <double>[];
      for (final item in cells) {
        if (item is Map) {
          sohVals.add(_toDouble(item['sohPct'], 95.0));
          rulVals.add(_toDouble(item['rulCycles'], 400.0));
        }
      }
      if (sohVals.isNotEmpty) {
        avgSoh = sohVals.reduce((a, b) => a + b) / sohVals.length;
      }
      if (rulVals.isNotEmpty) {
        minRul = rulVals.reduce((a, b) => a < b ? a : b);
      }
    }

    return BmsCycle(
      id: doc.id,
      cycleAge: _toInt(data['cycleAge']),
      type: (data['type'] as String?) ?? 'Discharging',
      durationS: _toInt(data['durationS']),
      minV: _toDouble(data['minV']),
      meanV: _toDouble(data['meanV']),
      maxV: _toDouble(data['maxV']),
      meanTempC: _toDouble(data['meanTempC'], 25.0),
      startSoc: _toDouble(data['startSoc'], 100.0),
      endSoc: _toDouble(data['endSoc'], 20.0),
      energyWh: _toDouble(data['energyWh'], 18.0),
      sohPct: avgSoh,
      rulCycles: minRul,
      endedAt: _toDateTime(data['endedAt']),
    );
  }

  static List<BmsCycle> demoList() {
    final now = DateTime.now();
    return [
      BmsCycle(
        id: 'demo-cycle-142',
        cycleAge: 142,
        type: 'Discharging',
        durationS: 3420,
        minV: 3.12,
        meanV: 3.74,
        maxV: 4.16,
        meanTempC: 33.4,
        startSoc: 92,
        endSoc: 38,
        energyWh: 14.2,
        sohPct: 94.2,
        rulCycles: 410,
        endedAt: now.subtract(const Duration(hours: 2)),
      ),
      BmsCycle(
        id: 'demo-cycle-141',
        cycleAge: 141,
        type: 'Charging',
        durationS: 4800,
        minV: 3.08,
        meanV: 3.85,
        maxV: 4.20,
        meanTempC: 30.8,
        startSoc: 20,
        endSoc: 92,
        energyWh: 18.6,
        sohPct: 94.3,
        rulCycles: 412,
        endedAt: now.subtract(const Duration(hours: 6)),
      ),
      BmsCycle(
        id: 'demo-cycle-140',
        cycleAge: 140,
        type: 'Discharging',
        durationS: 4100,
        minV: 3.04,
        meanV: 3.71,
        maxV: 4.18,
        meanTempC: 35.2,
        startSoc: 98,
        endSoc: 20,
        energyWh: 19.4,
        sohPct: 94.4,
        rulCycles: 415,
        endedAt: now.subtract(const Duration(days: 1, hours: 3)),
      ),
    ];
  }
}

/// Alert document stored at `devices/{deviceId}/alerts/{autoId}`.
class BmsAlert {
  final String id;
  final String title;
  final String description;
  final AlertSeverity severity;
  final int? cellIndex;
  final bool resolved;
  final DateTime createdAt;

  const BmsAlert({
    required this.id,
    required this.title,
    required this.description,
    required this.severity,
    required this.cellIndex,
    required this.resolved,
    required this.createdAt,
  });

  factory BmsAlert.fromFirestore(DocumentSnapshot<Map<String, dynamic>> doc) {
    final data = doc.data() ?? <String, dynamic>{};
    return BmsAlert(
      id: doc.id,
      title: (data['title'] as String?) ?? 'BMS Alert',
      description: (data['description'] as String?) ?? '',
      severity: _parseSeverity((data['severity'] as String?) ?? 'info'),
      cellIndex: data['cellIndex'] is num ? (data['cellIndex'] as num).toInt() : null,
      resolved: (data['resolved'] as bool?) ?? false,
      createdAt: _toDateTime(data['createdAt']),
    );
  }

  static AlertSeverity _parseSeverity(String s) {
    switch (s.toLowerCase()) {
      case 'critical':
        return AlertSeverity.critical;
      case 'warning':
        return AlertSeverity.warning;
      case 'success':
        return AlertSeverity.success;
      default:
        return AlertSeverity.info;
    }
  }

  static List<BmsAlert> demoList() {
    final now = DateTime.now();
    return [
      BmsAlert(
        id: 'demo-alert-1',
        title: 'Cell 2 SOH Drift',
        description: 'Cell 2 health (93.4%) is trailing Cell 1 & 3 slightly',
        severity: AlertSeverity.warning,
        cellIndex: 2,
        resolved: false,
        createdAt: now.subtract(const Duration(minutes: 12)),
      ),
      BmsAlert(
        id: 'demo-alert-2',
        title: 'Cell Imbalance',
        description: 'Voltage spread between Cell 2 and Cell 3 reached 30 mV',
        severity: AlertSeverity.info,
        cellIndex: null,
        resolved: true,
        createdAt: now.subtract(const Duration(hours: 2)),
      ),
      BmsAlert(
        id: 'demo-alert-3',
        title: 'Cycle Logged',
        description: 'Cycle #142 completed — SOH 94.2%, RUL ~410 cycles',
        severity: AlertSeverity.success,
        cellIndex: null,
        resolved: true,
        createdAt: now.subtract(const Duration(hours: 3)),
      ),
    ];
  }
}
