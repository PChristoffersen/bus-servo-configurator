<script lang="ts" context="module">
  import arrowBackIcon from "../assets/icons/material/arrow_back.svg?raw";
  import buildIcon from "../assets/icons/material/build.svg?raw";
  import batteryAlertIcon from "../assets/icons/material/battery_alert.svg?raw";
  import deviceThermostatIcon from "../assets/icons/material/device_thermostat.svg?raw";
  import electricBoltIcon from "../assets/icons/material/electric_bolt.svg?raw";
  import frontHandIcon from "../assets/icons/material/front_hand.svg?raw";
  import refreshIcon from "../assets/icons/material/refresh.svg?raw";
  import rotateRightIcon from "../assets/icons/material/rotate_right.svg?raw";
  import sensorsOffIcon from "../assets/icons/material/sensors_off.svg?raw";
  import settingsIcon from "../assets/icons/material/settings.svg?raw";
  import stopCircleIcon from "../assets/icons/material/stop_circle.svg?raw";
  import weightIcon from "../assets/icons/material/weight.svg?raw";

  const ICONS = {
    arrow_back: arrowBackIcon,
    battery_alert: batteryAlertIcon,
    build: buildIcon,
    device_thermostat: deviceThermostatIcon,
    electric_bolt: electricBoltIcon,
    front_hand: frontHandIcon,
    refresh: refreshIcon,
    rotate_right: rotateRightIcon,
    sensors_off: sensorsOffIcon,
    settings: settingsIcon,
    stop_circle: stopCircleIcon,
    weight: weightIcon
  };

  export type MaterialIconName = keyof typeof ICONS;
</script>

<script lang="ts">
  export let name: MaterialIconName;
</script>

<span class="material-icon" aria-hidden="true">{@html ICONS[name]}</span>

<style>
  .material-icon {
    display: inline-flex;
    flex: 0 0 auto;
    align-items: center;
    justify-content: center;
    line-height: 0;
  }

  .material-icon :global(svg) {
    display: block;
    width: 1em;
    height: 1em;
    fill: currentColor;
  }
</style>
