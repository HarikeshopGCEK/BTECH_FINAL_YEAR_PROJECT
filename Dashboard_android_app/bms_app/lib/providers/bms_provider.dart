import 'dart:async';
import 'package:firebase_auth/firebase_auth.dart';
import 'package:flutter/foundation.dart';
import 'package:shared_preferences/shared_preferences.dart';
import '../firebase_options.dart';
import '../models/bms_models.dart';
import '../services/firebase_bms_service.dart';

/// Central state provider bridging Firebase Firestore streams (when configured)
/// and local demo fallback data (before the Firebase project is created).
class BmsProvider extends ChangeNotifier {
  static const String _prefDeviceIdKey = 'active_bms_device_id';
  static const String _prefFirebaseSyncKey = 'firebase_sync_enabled';
  static const String defaultDeviceId = 'ups-bms-01';

  final FirebaseBmsService _service;

  String _activeDeviceId = defaultDeviceId;
  bool _firebaseSyncEnabled = true;
  bool _isDemoMode = !DefaultFirebaseOptions.isConfigured;
  bool _isLoading = false;
  String? _errorMessage;

  BmsDevice _device = BmsDevice.demo();
  List<BmsTelemetryPoint> _telemetry = BmsTelemetryPoint.demoSeries();
  List<BmsCycle> _cycles = BmsCycle.demoList();
  List<BmsAlert> _alerts = BmsAlert.demoList();

  StreamSubscription<User?>? _authSub;
  StreamSubscription<BmsDevice?>? _deviceSub;
  StreamSubscription<List<BmsTelemetryPoint>>? _telemetrySub;
  StreamSubscription<List<BmsCycle>>? _cyclesSub;
  StreamSubscription<List<BmsAlert>>? _alertsSub;

  BmsProvider({FirebaseBmsService? service})
      : _service = service ?? FirebaseBmsService() {
    _init();
  }

  bool get isFirebaseConfigured => DefaultFirebaseOptions.isConfigured;
  bool get isFirebaseReady => _service.isInitialized;
  bool get isDemoMode => _isDemoMode || !isFirebaseReady;
  bool get firebaseSyncEnabled => _firebaseSyncEnabled;
  bool get isLoading => _isLoading;
  String? get errorMessage => _errorMessage;
  String get activeDeviceId => _activeDeviceId;
  User? get currentUser => _service.currentUser;
  bool get isSignedIn => currentUser != null;

  BmsDevice get device => _device;
  List<BmsTelemetryPoint> get telemetry => _telemetry;
  List<BmsCycle> get cycles => _cycles;
  List<BmsAlert> get alerts => _alerts;

  Future<void> _init() async {
    final prefs = await SharedPreferences.getInstance();
    _activeDeviceId = prefs.getString(_prefDeviceIdKey) ?? defaultDeviceId;
    _firebaseSyncEnabled = prefs.getBool(_prefFirebaseSyncKey) ?? true;

    if (isFirebaseReady) {
      _authSub = _service.authStateChanges().listen((user) {
        if (user != null && _firebaseSyncEnabled) {
          _isDemoMode = false;
          _subscribeToDeviceStreams();
        } else {
          _cancelDataStreams();
        }
        notifyListeners();
      });

      if (_service.currentUser != null && _firebaseSyncEnabled) {
        _isDemoMode = false;
        _subscribeToDeviceStreams();
      }
    } else {
      _loadDemoData();
    }
    notifyListeners();
  }

  void enterDemoMode() {
    _isDemoMode = true;
    _errorMessage = null;
    _cancelDataStreams();
    _loadDemoData();
    notifyListeners();
  }

  Future<bool> signIn(String email, String password) async {
    _errorMessage = null;
    if (!isFirebaseReady) {
      enterDemoMode();
      return true;
    }

    _isLoading = true;
    notifyListeners();
    try {
      await _service.signInWithEmail(email: email, password: password);
      _isDemoMode = false;
      if (_firebaseSyncEnabled) _subscribeToDeviceStreams();
      return true;
    } on FirebaseAuthException catch (e) {
      _errorMessage = e.message ?? e.code;
      return false;
    } catch (e) {
      _errorMessage = e.toString();
      return false;
    } finally {
      _isLoading = false;
      notifyListeners();
    }
  }

  Future<bool> register(
    String email,
    String password, {
    String? displayName,
  }) async {
    _errorMessage = null;
    if (!isFirebaseReady) {
      enterDemoMode();
      return true;
    }

    _isLoading = true;
    notifyListeners();
    try {
      await _service.registerWithEmail(
        email: email,
        password: password,
        displayName: displayName,
      );
      _isDemoMode = false;
      if (_firebaseSyncEnabled) _subscribeToDeviceStreams();
      return true;
    } on FirebaseAuthException catch (e) {
      _errorMessage = e.message ?? e.code;
      return false;
    } catch (e) {
      _errorMessage = e.toString();
      return false;
    } finally {
      _isLoading = false;
      notifyListeners();
    }
  }

  Future<String?> sendPasswordReset(String email) async {
    if (!isFirebaseReady) {
      return 'Firebase is not configured yet (Demo Mode active).';
    }
    try {
      await _service.sendPasswordReset(email);
      return null;
    } on FirebaseAuthException catch (e) {
      return e.message ?? e.code;
    } catch (e) {
      return e.toString();
    }
  }

  Future<void> signOut() async {
    _cancelDataStreams();
    await _service.signOut();
    _isDemoMode = !isFirebaseReady;
    _loadDemoData();
    notifyListeners();
  }

  Future<void> setActiveDeviceId(String deviceId) async {
    final trimmed = deviceId.trim();
    if (trimmed.isEmpty || trimmed == _activeDeviceId) return;
    _activeDeviceId = trimmed;
    final prefs = await SharedPreferences.getInstance();
    await prefs.setString(_prefDeviceIdKey, _activeDeviceId);

    if (!isDemoMode && _firebaseSyncEnabled && isFirebaseReady) {
      _subscribeToDeviceStreams();
    } else {
      _loadDemoData();
    }
    notifyListeners();
  }

  Future<void> setFirebaseSyncEnabled(bool enabled) async {
    _firebaseSyncEnabled = enabled;
    final prefs = await SharedPreferences.getInstance();
    await prefs.setBool(_prefFirebaseSyncKey, enabled);

    if (enabled && !isDemoMode && isFirebaseReady && isSignedIn) {
      _subscribeToDeviceStreams();
    } else {
      _cancelDataStreams();
    }
    notifyListeners();
  }

  void refreshStreams() {
    if (!isDemoMode && _firebaseSyncEnabled && isFirebaseReady && isSignedIn) {
      _subscribeToDeviceStreams();
    } else {
      _loadDemoData();
      notifyListeners();
    }
  }

  Future<void> resolveAlert(String alertId) async {
    if (isDemoMode) {
      _alerts = _alerts
          .map((a) => a.id == alertId
              ? BmsAlert(
                  id: a.id,
                  title: a.title,
                  description: a.description,
                  severity: a.severity,
                  cellIndex: a.cellIndex,
                  resolved: true,
                  createdAt: a.createdAt,
                )
              : a)
          .toList();
      notifyListeners();
      return;
    }
    await _service.resolveAlert(_activeDeviceId, alertId);
  }

  Future<void> markAllAlertsResolved() async {
    if (isDemoMode) {
      _alerts = _alerts
          .map((a) => BmsAlert(
                id: a.id,
                title: a.title,
                description: a.description,
                severity: a.severity,
                cellIndex: a.cellIndex,
                resolved: true,
                createdAt: a.createdAt,
              ))
          .toList();
      notifyListeners();
      return;
    }
    final unresolved =
        _alerts.where((a) => !a.resolved).map((a) => a.id).toList();
    await _service.markAllAlertsResolved(_activeDeviceId, unresolved);
  }

  void _subscribeToDeviceStreams() {
    _cancelDataStreams();

    _deviceSub = _service.watchDevice(_activeDeviceId).listen(
      (doc) {
        if (doc != null) {
          _device = doc;
          _errorMessage = null;
          notifyListeners();
        }
      },
      onError: (Object err) {
        _errorMessage = err.toString();
        notifyListeners();
      },
    );

    _telemetrySub = _service.watchTelemetry(_activeDeviceId, limit: 120).listen(
      (points) {
        _telemetry = points;
        notifyListeners();
      },
      onError: (Object err) {
        _errorMessage = err.toString();
        notifyListeners();
      },
    );

    _cyclesSub = _service.watchCycles(_activeDeviceId, limit: 50).listen(
      (items) {
        _cycles = items;
        notifyListeners();
      },
      onError: (Object err) {
        _errorMessage = err.toString();
        notifyListeners();
      },
    );

    _alertsSub = _service.watchAlerts(_activeDeviceId, limit: 50).listen(
      (items) {
        _alerts = items;
        notifyListeners();
      },
      onError: (Object err) {
        _errorMessage = err.toString();
        notifyListeners();
      },
    );
  }

  void _loadDemoData() {
    _device = BmsDevice.demo(deviceId: _activeDeviceId);
    _telemetry = BmsTelemetryPoint.demoSeries();
    _cycles = BmsCycle.demoList();
    _alerts = BmsAlert.demoList();
  }

  void _cancelDataStreams() {
    _deviceSub?.cancel();
    _telemetrySub?.cancel();
    _cyclesSub?.cancel();
    _alertsSub?.cancel();
    _deviceSub = null;
    _telemetrySub = null;
    _cyclesSub = null;
    _alertsSub = null;
  }

  @override
  void dispose() {
    _authSub?.cancel();
    _cancelDataStreams();
    super.dispose();
  }
}
