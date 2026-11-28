<script lang="ts">
  import arrowBackIcon from "../assets/icons/material/arrow_back.svg?raw";
  import refreshIcon from "../assets/icons/material/refresh.svg?raw";
  import settingsIcon from "../assets/icons/material/settings.svg?raw";
  import stopCircleIcon from "../assets/icons/material/stop_circle.svg?raw";

  export let name: "arrow_back" | "refresh" | "settings" | "stop_circle";

  $: icon = name === "arrow_back"
    ? arrowBackIcon
    : name === "settings"
      ? settingsIcon
      : name === "stop_circle"
        ? stopCircleIcon
        : refreshIcon;
</script>

<span class="material-icon" aria-hidden="true">{@html icon}</span>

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
