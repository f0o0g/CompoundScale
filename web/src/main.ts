import {createApp} from 'vue'
import App from './App.vue'
import './style.css'
import Icon from './Icon.vue'

createApp(App).component('Ico', Icon).mount('#app')

declare module 'vue' {
  export interface GlobalComponents { Ico: typeof Icon }
}
