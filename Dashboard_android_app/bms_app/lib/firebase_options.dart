// Firebase configuration for SmartBMS (`smart-bms-e774d`).
// Both Web and Android options are populated.

import 'package:firebase_core/firebase_core.dart' show FirebaseOptions;
import 'package:flutter/foundation.dart'
    show defaultTargetPlatform, kIsWeb, TargetPlatform;

class DefaultFirebaseOptions {
  static const String _placeholder = 'YOUR_FIREBASE_PROJECT_ID';

  static bool get isConfigured {
    if (kIsWeb) {
      return web.projectId != _placeholder &&
          web.apiKey != 'YOUR_WEB_API_KEY';
    }
    return android.projectId != _placeholder &&
        android.apiKey != 'YOUR_ANDROID_API_KEY';
  }

  static FirebaseOptions get currentPlatform {
    if (kIsWeb) {
      return web;
    }
    switch (defaultTargetPlatform) {
      case TargetPlatform.android:
        return android;
      case TargetPlatform.iOS:
        return ios;
      default:
        throw UnsupportedError(
          'DefaultFirebaseOptions are not supported for this platform.',
        );
    }
  }

  static const FirebaseOptions web = FirebaseOptions(
    apiKey: 'AIzaSyCg4xVs0iL5Vrf36e5HNPf5BFx-EMNy82Q',
    appId: '1:193461205881:web:76b8ccf5b947ef55740da8',
    messagingSenderId: '193461205881',
    projectId: 'smart-bms-e774d',
    authDomain: 'smart-bms-e774d.firebaseapp.com',
    storageBucket: 'smart-bms-e774d.firebasestorage.app',
    measurementId: 'G-V0JYJWX19V',
  );

  static const FirebaseOptions android = FirebaseOptions(
    apiKey: 'AIzaSyCYmP-WUxxLScZQtTqW3wSAI7vPY2SHBPw',
    appId: '1:193461205881:android:b965f21a086c95d7740da8',
    messagingSenderId: '193461205881',
    projectId: 'smart-bms-e774d',
    storageBucket: 'smart-bms-e774d.firebasestorage.app',
  );

  static const FirebaseOptions ios = FirebaseOptions(
    apiKey: 'YOUR_IOS_API_KEY',
    appId: '1:193461205881:ios:0000000000000000',
    messagingSenderId: '193461205881',
    projectId: _placeholder,
    storageBucket: 'smart-bms-e774d.firebasestorage.app',
    iosBundleId: 'com.example.bmsApp',
  );
}
