package com.example.invernaderoapp

import android.Manifest
import android.annotation.SuppressLint
import android.bluetooth.BluetoothAdapter
import android.bluetooth.BluetoothManager
import android.bluetooth.BluetoothSocket
import android.content.pm.PackageManager
import android.os.Build
import android.os.Bundle
import androidx.activity.ComponentActivity
import androidx.activity.compose.setContent
import androidx.activity.result.contract.ActivityResultContracts
import androidx.compose.foundation.layout.*
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.*
import androidx.compose.runtime.*
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import androidx.core.content.ContextCompat
import kotlinx.coroutines.*
import java.io.BufferedReader
import java.io.InputStream
import java.io.InputStreamReader
import java.io.OutputStream
import java.net.InetSocketAddress
import java.net.Socket
import java.util.UUID

class MainActivity : ComponentActivity() {

    private val sppUuid: UUID = UUID.fromString("00001101-0000-1000-8000-00805F9B34FB")

    // Canales de comunicación (Bluetooth y Wi-Fi)
    private var bluetoothSocket: BluetoothSocket? = null
    private var wifiSocket: Socket? = null
    private var outputStreamActivo: OutputStream? = null

    private val scope = CoroutineScope(Dispatchers.IO + SupervisorJob())

    // Estados de la interfaz
    private var modoWifi by mutableStateOf(false) // false = Bluetooth, true = Wi-Fi
    private var ipNodeMcu by mutableStateOf("192.168.1.100")
    private var estadoConexion by mutableStateOf("Desconectado")
    private var conectado by mutableStateOf(false)

    // Lecturas de sensores
    private var temperatura by mutableStateOf("--.-")
    private var humedadTierra by mutableStateOf("--")
    private var humedadAmbiente by mutableStateOf("--")

    // Estados de actuadores
    private var bombaActiva by mutableStateOf(false)
    private var ledRojoActivo by mutableStateOf(false)
    private var ledAzulActivo by mutableStateOf(false)
    private var alarmaActiva by mutableStateOf(false)

    private val pedirPermisosLauncher = registerForActivityResult(
        ActivityResultContracts.RequestMultiplePermissions()
    ) { permisos ->
        if (permisos.values.all { it }) {
            conectarBluetooth()
        } else {
            estadoConexion = "Permisos de Bluetooth denegados"
        }
    }

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        setContent {
            MaterialTheme {
                Surface(
                    modifier = Modifier.fillMaxSize(),
                    color = MaterialTheme.colorScheme.background
                ) {
                    PantallaInvernadero()
                }
            }
        }
    }


    // INTERFAZ GRÁFICA (JETPACK COMPOSE)

    @Composable
    fun PantallaInvernadero() {
        Column(
            modifier = Modifier
                .fillMaxSize()
                .padding(16.dp)
                .verticalScroll(rememberScrollState()),
            verticalArrangement = Arrangement.spacedBy(14.dp)
        ) {
            Text(
                text = "Invernadero Inteligente",
                fontSize = 24.sp,
                fontWeight = FontWeight.Bold
            )

            // Selector de modo de conexión (Bluetooth vs Wi-Fi)
            Row(
                modifier = Modifier.fillMaxWidth(),
                horizontalArrangement = Arrangement.spacedBy(8.dp)
            ) {
                FilterChip(
                    selected = !modoWifi,
                    onClick = { if (!conectado) modoWifi = false },
                    label = { Text("Bluetooth (HC-05)") },
                    modifier = Modifier.weight(1f)
                )
                FilterChip(
                    selected = modoWifi,
                    onClick = { if (!conectado) modoWifi = true },
                    label = { Text("Wi-Fi (NodeMCU)") },
                    modifier = Modifier.weight(1f)
                )
            }

            // Tarjeta de conexión
            Card(modifier = Modifier.fillMaxWidth()) {
                Column(
                    modifier = Modifier
                        .fillMaxWidth()
                        .padding(16.dp),
                    verticalArrangement = Arrangement.spacedBy(10.dp)
                ) {
                    if (modoWifi) {
                        OutlinedTextField(
                            value = ipNodeMcu,
                            onValueChange = { ipNodeMcu = it },
                            label = { Text("IP de NodeMCU (ej. 192.168.1.45)") },
                            singleLine = true,
                            enabled = !conectado,
                            modifier = Modifier.fillMaxWidth()
                        )
                    }

                    Row(
                        modifier = Modifier.fillMaxWidth(),
                        horizontalArrangement = Arrangement.SpaceBetween,
                        verticalAlignment = Alignment.CenterVertically
                    ) {
                        Column(modifier = Modifier.weight(1f)) {
                            Text(
                                text = if (modoWifi) "Enlace Wi-Fi (Puerto 8080)" else "Módulo Bluetooth HC-05",
                                fontWeight = FontWeight.SemiBold
                            )
                            Text(
                                text = estadoConexion,
                                color = if (conectado) Color(0xFF2E7D32) else Color(0xFFC62828),
                                fontSize = 13.sp
                            )
                        }
                        Button(
                            onClick = {
                                if (conectado) {
                                    desconectar()
                                } else if (modoWifi) {
                                    conectarWifi()
                                } else {
                                    verificarPermisosBluetooth()
                                }
                            }
                        ) {
                            Text(if (conectado) "Desconectar" else "Conectar")
                        }
                    }
                }
            }

            // Lecturas en tiempo real
            Text(
                text = "Lecturas en Tiempo Real",
                fontSize = 18.sp,
                fontWeight = FontWeight.SemiBold
            )

            Row(
                modifier = Modifier.fillMaxWidth(),
                horizontalArrangement = Arrangement.spacedBy(8.dp)
            ) {
                TarjetaSensor("Temp.", "$temperatura °C", Modifier.weight(1f))
                TarjetaSensor("H. Tierra", "$humedadTierra %", Modifier.weight(1f))
                TarjetaSensor("H. Amb.", "$humedadAmbiente %", Modifier.weight(1f))
            }

            // Control de Actuadores
            Text(
                text = "Control de Actuadores",
                fontSize = 18.sp,
                fontWeight = FontWeight.SemiBold
            )

            Card(modifier = Modifier.fillMaxWidth()) {
                Column(modifier = Modifier.padding(16.dp)) {
                    FilaControl("Bomba de Riego", bombaActiva) { activo ->
                        bombaActiva = activo
                        enviarComando(if (activo) 'B' else 'b')
                    }
                    HorizontalDivider(modifier = Modifier.padding(vertical = 8.dp))

                    FilaControl("LED Rojo", ledRojoActivo) { activo ->
                        ledRojoActivo = activo
                        enviarComando(if (activo) 'R' else 'r')
                    }
                    HorizontalDivider(modifier = Modifier.padding(vertical = 8.dp))

                    FilaControl("LED Azul", ledAzulActivo) { activo ->
                        ledAzulActivo = activo
                        enviarComando(if (activo) 'A' else 'a')
                    }
                    HorizontalDivider(modifier = Modifier.padding(vertical = 8.dp))

                    FilaControl("Alarma Sonora (Buzzer)", alarmaActiva) { activo ->
                        alarmaActiva = activo
                        enviarComando(if (activo) 'S' else 's')
                    }
                }
            }
        }
    }

    @Composable
    fun TarjetaSensor(titulo: String, valor: String, modifier: Modifier = Modifier) {
        Card(modifier = modifier) {
            Column(
                modifier = Modifier
                    .fillMaxWidth()
                    .padding(12.dp),
                horizontalAlignment = Alignment.CenterHorizontally
            ) {
                Text(text = titulo, fontSize = 13.sp, color = Color.Gray)
                Spacer(modifier = Modifier.height(4.dp))
                Text(text = valor, fontSize = 18.sp, fontWeight = FontWeight.Bold)
            }
        }
    }

    @Composable
    fun FilaControl(nombre: String, estado: Boolean, onCambio: (Boolean) -> Unit) {
        Row(
            modifier = Modifier.fillMaxWidth(),
            horizontalArrangement = Arrangement.SpaceBetween,
            verticalAlignment = Alignment.CenterVertically
        ) {
            Text(text = nombre, fontSize = 16.sp)
            Switch(
                checked = estado,
                onCheckedChange = onCambio,
                enabled = conectado
            )
        }
    }


    // LÓGICA BLUETOOTH (HC-05)

    private fun verificarPermisosBluetooth() {
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.S) {
            val permisos = arrayOf(
                Manifest.permission.BLUETOOTH_CONNECT,
                Manifest.permission.BLUETOOTH_SCAN
            )
            if (permisos.all { ContextCompat.checkSelfPermission(this, it) == PackageManager.PERMISSION_GRANTED }) {
                conectarBluetooth()
            } else {
                pedirPermisosLauncher.launch(permisos)
            }
        } else {
            conectarBluetooth()
        }
    }

    @SuppressLint("MissingPermission")
    private fun conectarBluetooth() {
        val btManager = getSystemService(BLUETOOTH_SERVICE) as BluetoothManager
        val btAdapter: BluetoothAdapter? = btManager.adapter

        if (btAdapter == null || !btAdapter.isEnabled) {
            estadoConexion = "Enciende el Bluetooth del teléfono"
            return
        }

        val dispositivo = btAdapter.bondedDevices.find { it.name == "HC-05" }
        if (dispositivo == null) {
            estadoConexion = "Empareja el HC-05 en Ajustes primero"
            return
        }

        estadoConexion = "Conectando por Bluetooth..."

        scope.launch {
            try {
                val socket = dispositivo.createRfcommSocketToServiceRecord(sppUuid)
                btAdapter.cancelDiscovery()
                socket.connect()
                bluetoothSocket = socket
                outputStreamActivo = socket.outputStream

                withContext(Dispatchers.Main) {
                    conectado = true
                    estadoConexion = "Conectado vía Bluetooth"
                }

                escucharFlujoDatos(socket.inputStream)
            } catch (e: Exception) {
                withContext(Dispatchers.Main) {
                    conectado = false
                    estadoConexion = "Error de conexión Bluetooth"
                }
            }
        }
    }


    // LÓGICA WI-FI (NODEMCU TCP PUERTO 8080)

    private fun conectarWifi() {
        val ipLimpia = ipNodeMcu.trim()
        if (ipLimpia.isEmpty()) {
            estadoConexion = "Ingresa una IP válida"
            return
        }

        estadoConexion = "Conectando por Wi-Fi..."

        scope.launch {
            try {
                val socket = Socket()
                socket.connect(InetSocketAddress(ipLimpia, 8080), 3000)
                wifiSocket = socket
                outputStreamActivo = socket.getOutputStream()

                withContext(Dispatchers.Main) {
                    conectado = true
                    estadoConexion = "Conectado vía Wi-Fi ($ipLimpia)"
                }

                escucharFlujoDatos(socket.getInputStream())
            } catch (e: Exception) {
                withContext(Dispatchers.Main) {
                    conectado = false
                    estadoConexion = "No se pudo conectar a $ipLimpia"
                }
            }
        }
    }


    // LECTURA Y ENVÍO UNIFICADO (SIRVE TANTO PARA BLUETOOTH COMO PARA WI-FI)

    private suspend fun escucharFlujoDatos(inputStream: InputStream) {
        try {
            val reader = BufferedReader(InputStreamReader(inputStream))
            while (conectado) {
                val linea = reader.readLine() ?: break
                procesarTrama(linea.trim())
            }
        } catch (e: Exception) {
            withContext(Dispatchers.Main) {
                desconectar()
            }
        }
    }

    private suspend fun procesarTrama(trama: String) {
        val partes = trama.split(",")
        var tempNueva: String? = null
        var htNueva: String? = null
        var haNueva: String? = null

        for (parte in partes) {
            when {
                parte.startsWith("T:")  -> tempNueva = parte.removePrefix("T:")
                parte.startsWith("HT:") -> htNueva   = parte.removePrefix("HT:")
                parte.startsWith("HA:") -> haNueva   = parte.removePrefix("HA:")
            }
        }

        withContext(Dispatchers.Main) {
            tempNueva?.let { temperatura = it }
            htNueva?.let { humedadTierra = it }
            haNueva?.let { humedadAmbiente = it }
        }
    }

    private fun enviarComando(comando: Char) {
        scope.launch {
            try {
                outputStreamActivo?.write(comando.code)
                outputStreamActivo?.flush()
            } catch (e: Exception) {
                withContext(Dispatchers.Main) {
                    estadoConexion = "Error al enviar comando"
                }
            }
        }
    }

    private fun desconectar() {
        conectado = false
        estadoConexion = "Desconectado"
        outputStreamActivo = null
        try { bluetoothSocket?.close() } catch (_: Exception) {}
        try { wifiSocket?.close() } catch (_: Exception) {}
        bluetoothSocket = null
        wifiSocket = null
    }

    override fun onDestroy() {
        super.onDestroy()
        desconectar()
        scope.cancel()
    }
}