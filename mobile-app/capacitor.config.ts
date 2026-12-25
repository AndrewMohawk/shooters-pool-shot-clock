import type { CapacitorConfig } from '@capacitor/cli'

const config: CapacitorConfig = {
  appId: 'com.shooters.clock',
  appName: 'Shooters Pool Shot Clock',
  webDir: 'dist',
  backgroundColor: '#061c19',
  plugins: {
    BluetoothLe: {
      displayStrings: {
        scanning: 'Looking for Shooters Pool Shot Clock…',
        cancel: 'Cancel',
        availableDevices: 'Available clocks',
        noDeviceFound: 'No Shooters Pool Shot Clock found',
      },
    },
  },
}

export default config
