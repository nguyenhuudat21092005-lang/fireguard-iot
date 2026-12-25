
import { initializeApp } from "firebase/app";
import { getDatabase } from "firebase/database";
import { getAuth } from "firebase/auth";

// Cấu hình Firebase của dự án
const firebaseConfig = {
    apiKey: "AIzaSyCAEXYebRc2DS1rbhwCaRUBpH380LSOyAE",
    authDomain: "fire-alarm-iot-df73b.firebaseapp.com",
    databaseURL: "https://fire-alarm-iot-df73b-default-rtdb.asia-southeast1.firebasedatabase.app",
    projectId: "fire-alarm-iot-df73b",
    storageBucket: "fire-alarm-iot-df73b.firebasestorage.app",
    messagingSenderId: "677868201413",
    appId: "1:677868201413:web:8320fb803bbbd3ced817ac"
};

const app = initializeApp(firebaseConfig);

const database = getDatabase(app);

const auth = getAuth(app);

export { app, database, auth };